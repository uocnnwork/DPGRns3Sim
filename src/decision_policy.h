#pragma once
#include "model.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace dpgr_integrated {
struct Choice {int candidate=-1,target=-1;double score=0;bool promote=false;
    bool merge=false,replace=false,emergency=false,directDemand=false;};
struct AdaptiveChoices {Choice demand,coverage;};
struct Context {
    int go=0,n=0,horizonMs=5000,joinMs=700,formationMs=700;
    int64_t now=0;
    double range=22.0,forecastErrorM=0;
    std::string policy="B0";
    bool useDemand=true;
    bool separateFlows=false;
};
inline bool Fresh(const Robot& self,int i,int64_t now) {
    auto it=self.peer.status.find(i);
    return it!=self.peer.status.end()&&now-it->second.seen<=1300&&
        it->second.epoch==self.epoch;
}
// This is a pure local policy: it cannot access simulator nodes, global jobs,
// other Robot states, future motion or the output/metric collector.
inline Choice Select(const Robot& self,const Context& c) {
    Choice best;
    if(c.now-self.ownObservation.seen>1300)return best;
    const double gx=self.ownObservation.x,gy=self.ownObservation.y;
    for(int i:self.roster)if(i!=c.go&&Fresh(self,i,c.now)) {
        const auto failed=self.failedUntil.find(i);
        if(failed!=self.failedUntil.end()&&failed->second>c.now)continue;
        const auto& s=self.peer.status.at(i);
        const double edge=std::hypot(s.x-gx,s.y-gy);
        if(c.now<s.readyAt||c.now<self.readyAt)continue;
        if(c.policy!="B0") {
            for(const auto& [peer,b]:self.peer.neighbors)
                if(peer!=c.go&&c.now-b.seen<1300&&b.capacity>4&&
                   b.roster.size()<static_cast<size_t>(b.capacity)&&
                   std::hypot(s.x-b.x,s.y-b.y)<c.range-2) {
                    const double score=edge-std::hypot(s.x-b.x,s.y-b.y);
                    if(score>best.score+2)best={i,peer,score,false};
                }
        }
        if(c.policy=="B0"||c.policy=="B1")continue;
        if(i%5!=2)continue; // R4 provision; removal is I8.
        const int c1=(i/5)*5+3,c2=(i/5)*5+4;
        if(c2>=c.n||!self.roster.count(c1)||!self.roster.count(c2)||
           !Fresh(self,c1,c.now)||!Fresh(self,c2,c.now)||self.roster.size()<4)continue;
        const auto p1=self.peer.status.at(c1),p2=self.peer.status.at(c2);
        const double horizon=c.horizonMs/1000.0;
        const auto predicted=[horizon](const Status& a,const Status& b) {
            return std::hypot(a.x+a.vx*horizon-b.x-b.vx*horizon,
                              a.y+a.vy*horizon-b.y-b.vy*horizon);
        };
        if(predicted(s,p1)>c.range-3-c.forecastErrorM||
           predicted(s,p2)>c.range-3-c.forecastErrorM||
           edge>c.range-3-c.forecastErrorM)continue;
        const double coverage=std::max(std::hypot(p1.x-gx,p1.y-gy),
                                       std::hypot(p2.x-gx,p2.y-gy));
        double score=coverage;
        if(c.policy!="B2") {
            score=0;
            for(const auto& [jid,d]:self.peer.demand)
                if(d.epoch==self.epoch&&d.deadline>c.now+c.joinMs+c.formationMs&&
                   c.now-d.seen<d.ttlMs&&
                   (d.src==c1||d.src==c2||d.src==c.go)&&
                   (d.dst==c1||d.dst==c2||d.dst==c.go))
                    score+=d.bytes*d.priority;
            if(c.policy=="B5") {
                const double risk=c.forecastErrorM+std::abs(p1.x-s.x)*.1+
                    std::abs(p2.x-s.x)*.1;
                score-=risk*350;
                score+=(p1.deficit+p2.deficit)*80;
            }
            if(coverage>15)score=std::max(score,
                (c.policy=="B5"?3500.0:1000.0)+coverage*10);
        }
        const double margin=c.policy=="B2"?15:c.policy=="B5"?3500:1000;
        if(score>margin&&score>best.score)best={i,-1,score,true};
    }
    return best;
}
// Phase C uses only the GO's own observation and packet-derived caches. All
// scores are in approximate utility units; hard reachability/capacity checks
// precede scoring, so a high demand never authorizes an unsafe transition.
inline AdaptiveChoices SelectAdaptiveCandidates(const Robot& self,const Context& c) {
    Choice best,demandBest;
    if(c.now-self.ownObservation.seen>1300||c.now<self.readyAt)return {};
    const double gx=self.ownObservation.x,gy=self.ownObservation.y;
    const double horizon=c.horizonMs/1000.0;
    int livePins=0;
    for(const auto& [key,until]:self.routePins)if(until>c.now)++livePins;
    auto predicted=[horizon](const Status& a,const Status& b) {
        return std::hypot(a.x+a.vx*horizon-b.x-b.vx*horizon,
                          a.y+a.vy*horizon-b.y-b.vy*horizon);
    };
    auto demandBetween=[&](int a,int b) {
        double value=0;
        if(!c.useDemand)return value;
        for(const auto& [id,d]:self.peer.demand)
            if(d.epoch==self.epoch&&c.now-d.seen<d.ttlMs&&
               d.deadline>c.now+c.joinMs&&
               ((d.src==a&&d.dst==b)||(d.src==b&&d.dst==a)))
                value+=d.bytes*(1+d.priority);
        return value;
    };
    for(int i:self.roster)if(i!=c.go&&Fresh(self,i,c.now)) {
        const auto& s=self.peer.status.at(i);
        if(c.now<s.readyAt||
           (self.failedUntil.count(i)&&self.failedUntil.at(i)>c.now))continue;
        const double oldDist=std::hypot(s.x-gx,s.y-gy);
        const double oldPredictedDist=std::hypot(
            s.x+s.vx*horizon-gx-self.velocityX*horizon,
            s.y+s.vy*horizon-gy-self.velocityY*horizon);
        const bool forecastExit=oldPredictedDist>=c.range-3-c.forecastErrorM;
        const bool emergency=oldDist>=c.range-4-c.forecastErrorM||forecastExit;
        double localTraffic=0;
        for(int member:self.roster)if(member!=i)
            localTraffic+=demandBetween(i,member);
        for(const auto& [peer,b]:self.peer.neighbors)
            if(peer!=c.go&&c.now-b.seen<1300&&b.capacity>0&&
               b.roster.size()<static_cast<size_t>(b.capacity)) {
                const double newDist=std::hypot(s.x-b.x,s.y-b.y);
                const double predictedDist=std::hypot(s.x+s.vx*horizon-b.x,
                    s.y+s.vy*horizon-b.y);
                if(newDist>=c.range-2-c.forecastErrorM||
                   predictedDist>=c.range-2-c.forecastErrorM)continue;
                // Reassociation costs seconds of outage. A coverage-only move
                // must improve current or forecast geometry by a real margin;
                // merely being in two GO coverage discs is insufficient.
                const bool coverageGain=newDist+3.0<oldDist||
                    (forecastExit&&predictedDist+3.0<oldPredictedDist);
                double traffic=0;
                for(int member:b.roster)traffic+=demandBetween(i,member);
                // A job requires source and destination in one group. A GO
                // control/data route is not equivalent to serving that job.
                // Prefer a safe admission that creates the required group;
                // local jobs of this client are the competing demand.
                const double directGain=traffic-localTraffic;
                if(directGain>0) {
                    const double demandScore=directGain+
                        std::max(0.0,oldDist-newDist)*10;
                    if(demandScore>demandBest.score)
                        demandBest={i,peer,demandScore,false,false,false,
                            emergency,true};
                }
                const double score=std::max(0.0,oldDist-newDist)*110+
                    (c.separateFlows?0:traffic*0.03)+
                    (c.useDemand?s.deficit*45:0)-300-c.forecastErrorM*90+
                    (emergency?350:0)+(forecastExit?500:0);
                if(coverageGain&&score>best.score&&score>(emergency?50:200))
                    best={i,peer,score,false,false,false,emergency};
            }
        if(!s.canLead||s.maxGoCapacity<2||s.resource<20||
           oldDist>=c.range-2-c.forecastErrorM)continue;
        int followers=0;double coverage=0,traffic=0;
        for(int j:self.roster)if(j!=i&&j!=c.go&&Fresh(self,j,c.now)) {
            const auto& f=self.peer.status.at(j);
            if(predicted(s,f)>=c.range-3-c.forecastErrorM)continue;
            const double oldF=std::hypot(f.x-gx,f.y-gy);
            const double newF=std::hypot(f.x-s.x,f.y-s.y);
            if(newF+2>=oldF)continue;
            ++followers;
            coverage+=std::max(0.0,oldF-newF)*90;
            traffic+=demandBetween(i,j);
            for(int k:self.roster)if(k!=j&&k!=c.go&&k!=i)
                traffic+=demandBetween(j,k)*0.25;
        }
        if(followers==0)continue;
        const int served=std::min(followers,s.maxGoCapacity-1);
        const double score=coverage*served/followers+
            (c.separateFlows?0:traffic*0.04)+
            (c.useDemand?s.deficit*45:0)+s.resource*2-500-c.forecastErrorM*100-
            static_cast<double>(c.formationMs+c.joinMs)*0.08-livePins*200+
            (emergency?350:0);
        if(score>best.score&&score>(emergency?50:250))
            best={i,-1,score,true,false,false,emergency};
    }
    // Promotion and reassignment above remain eligible during data traffic.
    // Demoting this GO would disrupt its own jobs and queued packets, so only
    // this GO's merge transaction waits for local quiescence; other GOs keep
    // making independent coverage and demand decisions.
    if(c.now>=self.cooldownUntil&&c.now-self.lastRoleDecisionAt>=2000&&
       self.releasedIntent.empty()&&self.dataQueue==0&&livePins==0) {
        for(const auto& [target,b]:self.peer.neighbors) {
            if(target==c.go||b.via!=-1||c.now-b.seen>1300||
               b.capacity<static_cast<int>(b.roster.size()+self.roster.size())||
               std::hypot(gx-b.x,gy-b.y)>=c.range-2-c.forecastErrorM)continue;
            bool reachable=true;
            for(int member:self.roster)if(member!=c.go) {
                if(!Fresh(self,member,c.now)){reachable=false;break;}
                const auto& s=self.peer.status.at(member);
                if(std::hypot(s.x-b.x,s.y-b.y)>=c.range-2-c.forecastErrorM||
                   std::hypot(s.x+s.vx*horizon-b.x,
                              s.y+s.vy*horizon-b.y)>=
                       c.range-2-c.forecastErrorM){reachable=false;break;}
            }
            if(!reachable)continue;
            double cross=0,local=0;
            if(c.useDemand)for(const auto& [id,d]:self.peer.demand)
                if(d.epoch==self.epoch&&c.now-d.seen<d.ttlMs&&
                   d.deadline>c.now+c.joinMs) {
                    if(self.roster.count(d.src)&&b.roster.count(d.dst)&&
                       (!self.failedUntil.count(d.src)||
                        self.failedUntil.at(d.src)<=c.now))
                        cross+=d.bytes*(1+d.priority);
                    if(self.roster.count(d.src)&&self.roster.count(d.dst))
                        local+=d.bytes*(1+d.priority);
                }
            const bool replacement=target==self.promotedChild&&self.roster.size()==1;
            bool orphanReturn=self.parentGo==target&&self.roster.size()==1;
            if(orphanReturn)for(const auto& [other,neighbor]:self.peer.neighbors)
                if(other!=target&&other!=c.go&&neighbor.via==-1&&
                   c.now-neighbor.seen<1300&&
                   std::hypot(neighbor.x-b.x,neighbor.y-b.y)>=
                       c.range-2-c.forecastErrorM) {
                    orphanReturn=false;break;
                }
            const double score=replacement?1000:orphanReturn?800:
                cross*0.03-local*0.03-(self.roster.size()-1)*300;
            if(score>best.score&&score>200)
                best={-1,target,score,false,true,replacement,false,
                    cross>local&&cross>0};
        }
    }
    // A feasible merge serves several cross-group clients together and may
    // remove a redundant GO. Otherwise the single-client direct job takes
    // precedence over coverage-only actions.
    if(best.directDemand)return {best,{}};
    return {demandBest,best};
}
inline Choice SelectAdaptive(const Robot& self,const Context& c) {
    const auto choices=SelectAdaptiveCandidates(self,c);
    return choices.demand.candidate>=0||choices.demand.merge?
        choices.demand:choices.coverage;
}
} // namespace dpgr_integrated
