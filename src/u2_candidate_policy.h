#pragma once
#include "model.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace dpgr_integrated {
// This policy is deliberately pure: it receives one GO's packet-derived state
// and one already-received remote snapshot. It cannot read the simulator's
// Robot vector, true positions, jobs array, or future motion.
struct U2Context {int64_t now=0;int sdOneWayMs=4000,joinMedianMs=19502,
    joinP90Ms=39647,clockGuardMs=100;double rangeM=22,forecastErrorM=0,
    dataGoodputKbps=37.581429;int relayBufferBytes=65536;
    bool allowDestMove=true,allowCarryRelay=true;};
struct U2BuildResult {std::vector<U2Candidate> candidates;std::string reason;
    int omittedCount=0;std::vector<std::string> rejected;};
struct U2Projected {double x=0,y=0,uncertaintyM=0;};

inline U2Projected ProjectU2(const SnapshotMember& m,double secondsAhead) {
    U2Projected p{m.x,m.y,m.uncertaintyM+0.05*secondsAhead};
    const double dx=m.goalX-m.x,dy=m.goalY-m.y,remaining=std::hypot(dx,dy);
    if(m.goalSpeed>0.01&&remaining>0.05) {
        const double travelled=std::min(remaining,m.goalSpeed*secondsAhead);
        p.x+=travelled*dx/remaining;p.y+=travelled*dy/remaining;
    } else {
        p.x+=m.vx*secondsAhead;p.y+=m.vy*secondsAhead;
    }
    return p;
}
inline SnapshotMember LocalU2Member(const Robot& self,int member,int64_t now) {
    SnapshotMember m;m.id=member;
    if(member==self.id) {
        m.positionKnown=self.ownObservation.seen>=0&&
            now-self.ownObservation.seen<=1300;
        m.x=self.ownObservation.x;m.y=self.ownObservation.y;
        m.vx=self.velocityX;m.vy=self.velocityY;
        m.goalX=self.goalX;m.goalY=self.goalY;m.goalSpeed=self.speed;
        m.ageMs=now-self.ownObservation.seen;m.readyAt=self.readyAt;
        for(const auto& [id,intent]:self.releasedIntent)
            if(intent.deadline>now) {
                m.queuedBytes+=intent.bytes;++m.demandCount;
            }
        for(const auto& [id,transfer]:self.localTransfers)
            if(!transfer.receiverAcked&&transfer.deadline>now&&
               (transfer.src==member||transfer.dst==member))m.busy=true;
        m.busy=m.busy||m.queuedBytes>0;
        return m;
    }
    auto it=self.peer.status.find(member);
    if(it==self.peer.status.end()||it->second.epoch!=self.epoch)return m;
    const auto& s=it->second;
    m.ageMs=now-s.observedAt;
    m.positionKnown=now-s.seen<=1300&&m.ageMs>=0&&m.ageMs<=1500;
    m.x=s.x;m.y=s.y;m.vx=s.vx;m.vy=s.vy;
    m.goalX=s.goalX;m.goalY=s.goalY;m.goalSpeed=s.goalSpeed;
    m.uncertaintyM=s.uncertaintyM;m.readyAt=s.readyAt;
    m.busy=s.busy;m.queuedBytes=s.queuedBytes;m.demandCount=s.demandCount;
    return m;
}
inline bool LocallyQuiescentU2(const Robot& self,int member,int64_t now) {
    for(const auto& [id,t]:self.localTransfers)
        if(t.deadline>now&&!t.receiverAcked&&
           (t.src==member||t.dst==member))return false;
    for(const auto& [id,d]:self.peer.demand)
        if(d.deadline>now&&now-d.seen<d.ttlMs&&
           (d.src==member||d.dst==member)&&
           self.roster.count(d.src)&&self.roster.count(d.dst))return false;
    return true;
}
inline bool HasOpenOwnDemandU2(const Robot& self,int member,int64_t now) {
    for(const auto& [id,d]:self.peer.demand)
        if(d.src==member&&d.deadline>now&&now-d.seen<d.ttlMs)return true;
    return false;
}
inline bool RemainingCoveredU2(const Robot& self,int moving,int64_t now,
                               double rangeM,double marginM) {
    if(self.ownObservation.seen<0||now-self.ownObservation.seen>1300)return false;
    for(int member:self.roster)if(member!=self.id&&member!=moving) {
        const auto m=LocalU2Member(self,member,now);
        if(!m.positionKnown||std::hypot(m.x-self.ownObservation.x,
                                       m.y-self.ownObservation.y)+
                             m.uncertaintyM>=rangeM-marginM)return false;
    }
    return true;
}
inline bool ReachableU2(const SnapshotMember& mover,
                        const SnapshotMember& target,
                        const U2Context& c,double* predictedRange,
                        double* uncertainty) {
    if(!mover.positionKnown||!target.positionKnown)return false;
    const double moverAge=mover.ageMs/1000.0;
    const double targetAge=target.ageMs/1000.0;
    if(moverAge<0||targetAge<0||moverAge>12||targetAge>12)return false;
    const double untilJoin=(2*c.sdOneWayMs+c.clockGuardMs+c.joinMedianMs)/1000.0;
    const double moverDt=untilJoin+moverAge;
    const double targetDt=untilJoin+targetAge;
    auto pm=ProjectU2(mover,moverDt),pt=ProjectU2(target,targetDt);
    *predictedRange=std::hypot(pm.x-pt.x,pm.y-pt.y);
    *uncertainty=pm.uncertaintyM+pt.uncertaintyM+c.forecastErrorM;
    const double current=std::hypot(mover.x-target.x,mover.y-target.y);
    // Motion is favourable when it does not materially increase the distance;
    // a stationary robot is neutral and remains eligible.
    const bool favourable=*predictedRange<=current+1.5||
        (mover.goalSpeed<=0.01&&target.goalSpeed<=0.01);
    return favourable&&*predictedRange+*uncertainty<c.rangeM-2.0;
}
inline U2BuildResult BuildU2Candidates(const Robot& self,const Demand& demand,
                                       const GoSnapshot& remote,
                                       const U2Context& c) {
    U2BuildResult out;
    if(self.role!=1||!self.roster.count(demand.src)||
       !remote.members.count(demand.dst)||remote.go==self.id||
       demand.deadline<=c.now||c.now-demand.seen>=demand.ttlMs||
       demand.epoch!=self.epoch) {out.reason="ownership_or_demand_stale";return out;}
    if(c.now<self.readyAt||c.now-remote.generatedAt>12000) {
        out.reason="dwell_or_snapshot_stale";return out;
    }
    const int64_t earliest=c.now+2*c.sdOneWayMs+c.clockGuardMs;
    const int64_t blobMs=static_cast<int64_t>(std::ceil(
        demand.bytes*8.0/c.dataGoodputKbps))+2500;
    const auto source=LocalU2Member(self,demand.src,c.now);
    auto dest=remote.members.at(demand.dst);
    auto targetGo=remote.members.at(remote.go);
    auto localGo=LocalU2Member(self,self.id,c.now);
    if(!source.positionKnown||!targetGo.positionKnown||!localGo.positionKnown) {
        out.reason="position_stale";return out;
    }
    targetGo.ageMs+=c.now-remote.generatedAt;
    dest.ageMs+=c.now-remote.generatedAt;
    const bool remoteHasRoom=remote.members.size()<static_cast<size_t>(remote.capacity);
    std::set<int> localReservations;
    for(const auto& [id,until]:self.admission)
        if(until>c.now&&!self.roster.count(id))localReservations.insert(id);
    for(const auto& [id,until]:self.u2InboundReservations)
        if(until>c.now&&!self.roster.count(id))localReservations.insert(id);
    const bool localHasRoom=self.roster.size()+localReservations.size()<
        static_cast<size_t>(self.capacity);
    const auto reject=[&](int caseId,int mover,const std::string& why) {
        out.rejected.push_back("case="+std::to_string(caseId)+
            ";mover="+std::to_string(mover)+";reason="+why);
    };
    const auto append=[&](int caseId,int mover,int oldGo,int newGo,
                          double range,double error,int transfers,double disruption) {
        const int64_t expected=earliest+c.joinMedianMs+transfers*blobMs;
        const int64_t conservative=earliest+c.joinP90Ms+transfers*blobMs;
        if(conservative>=demand.deadline) {
            reject(caseId,mover,"conservative_deadline");return;
        }
        out.candidates.push_back({caseId,mover,oldGo,newGo,earliest,
                                  expected,conservative,range,error,disruption});
    };
    if(demand.src==self.id)reject(2,demand.src,"source_is_go");
    else if(!remoteHasRoom)reject(2,demand.src,"target_capacity");
    else if(targetGo.readyAt>earliest||source.readyAt>earliest)
        reject(2,demand.src,"dwell");
    else if(!LocallyQuiescentU2(self,demand.src,c.now))
        reject(2,demand.src,"active_local_transfer");
    else if(!RemainingCoveredU2(self,demand.src,c.now,c.rangeM,2.0))
        reject(2,demand.src,"remaining_coverage");
    else {
        double range=0,error=0;
        if(ReachableU2(source,targetGo,c,&range,&error))
            append(2,demand.src,self.id,remote.go,range,error,1,
                   c.joinMedianMs+error*1000);
        else reject(2,demand.src,"forecast_range_or_motion");
    }
    if(!c.allowDestMove)reject(3,demand.dst,"u8_no_dst_move");
    else if(demand.dst==remote.go)reject(3,demand.dst,"destination_is_go");
    else if(!localHasRoom)reject(3,demand.dst,"source_capacity");
    else if(dest.readyAt>earliest)reject(3,demand.dst,"dwell");
    else if(dest.busy||dest.queuedBytes>0)
        reject(3,demand.dst,"destination_busy");
    else {
        double range=0,error=0;
        if(ReachableU2(dest,localGo,c,&range,&error))
            append(3,demand.dst,remote.go,self.id,range,error,1,
                   c.joinMedianMs+error*1000+dest.demandCount*2000);
        else reject(3,demand.dst,"forecast_range_or_motion");
    }
    const bool relayGroupReady=c.allowCarryRelay&&remoteHasRoom&&targetGo.readyAt<=earliest&&
        demand.bytes<=c.relayBufferBytes;
    if(!relayGroupReady)reject(4,-1,!c.allowCarryRelay?"u8_no_carry_relay":
        !remoteHasRoom?"target_capacity":
        targetGo.readyAt>earliest?"dwell":"relay_buffer");
    if(relayGroupReady)for(int relay:self.roster) {
        if(relay==self.id||relay==demand.src)continue;
        const auto m=LocalU2Member(self,relay,c.now);
        if(!m.positionKnown){reject(4,relay,"position_stale");continue;}
        if(m.readyAt>earliest){reject(4,relay,"dwell");continue;}
        if(m.busy||m.queuedBytes>0||m.demandCount>0||
           HasOpenOwnDemandU2(self,relay,c.now)) {
            reject(4,relay,"relay_busy");continue;
        }
        if(!LocallyQuiescentU2(self,relay,c.now)) {
            reject(4,relay,"active_local_transfer");continue;
        }
        if(!RemainingCoveredU2(self,relay,c.now,c.rangeM,2.0)) {
            reject(4,relay,"remaining_coverage");continue;
        }
        double range=0,error=0;
        if(ReachableU2(m,targetGo,c,&range,&error))
            append(4,relay,self.id,remote.go,range,error,2,
                   c.joinMedianMs+blobMs+error*1000);
        else reject(4,relay,"forecast_range_or_motion");
    }
    std::stable_sort(out.candidates.begin(),out.candidates.end(),
        [](const U2Candidate& a,const U2Candidate& b) {
            return std::tie(a.caseId,a.expectedDeliveryAt,a.disruptionCost,a.mover)<
                   std::tie(b.caseId,b.expectedDeliveryAt,b.disruptionCost,b.mover);
        });
    // The SD request in U3 has a fixed envelope budget. At most four relay
    // alternatives are offered; the ranking and omitted count are logged.
    if(out.candidates.size()>6) {
        out.omittedCount=static_cast<int>(out.candidates.size()-6);
        out.candidates.resize(6);
    }
    if(out.candidates.empty())out.reason="no_safe_candidate";
    return out;
}
} // namespace dpgr_integrated
