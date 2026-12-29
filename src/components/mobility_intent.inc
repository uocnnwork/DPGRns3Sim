// Internal component of the single integrated Engine.
    void LinkMaintenance(int i) {
        if(!phaseC||!(onlineGoals||n4Workload)||r[i].radioDown)return;
        auto& x=r[i];
        if(x.role==1) {
            // A GO cannot keep an unreachable client as a member forever.
            // STATUS is the membership lease refresh, independent of jobs.
            for(auto it=x.roster.begin();it!=x.roster.end();) {
                const int client=*it;
                if(client==i){++it;continue;}
                if(x.recoveryPending.count(client)&&
                   x.recoveryPending[client]>Now()){++it;continue;}
                const auto status=x.peer.status.find(client);
                const auto contact=x.lastClientContactAt.find(client);
                const int64_t age=contact!=x.lastClientContactAt.end()?
                    Now()-contact->second:status==x.peer.status.end()?Now():
                    Now()-status->second.seen;
                if(age>1500&&Now()-x.lastLinkProbeAt[client]>=700) {
                    x.lastLinkProbeAt[client]=Now();
                    Send(i,client,"LS|"+std::to_string(i)+"|"+
                        std::to_string(x.epoch));
                    Log("LINK_PROBE",i,client);
                }
                if(Now()>5500&&age>5000&&
                   Now()-x.lastLinkProbeAt[client]>=400) {
                    x.recentLeaseExpiredAt[client]=Now();
                    it=x.roster.erase(it);
                    x.peer.status.erase(client);
                    x.lastLinkProbeAt.erase(client);
                    x.lastClientContactAt.erase(client);
                    Log("CLIENT_LEASE_EXPIRED",i,client);
                } else ++it;
            }
            return;
        }
        // A pending move does not keep the old association alive. Continue
        // monitoring its GO while the client waits for the chosen slot; if
        // the link disappears, cancel the pending move and scan for recovery.
        if(x.role==0&&x.go>=0) {
            const int old=x.go;
            const auto parent=x.peer.neighbors.find(old);
            const int64_t age=parent==x.peer.neighbors.end()?Now():
                Now()-parent->second.seen;
            bool far=false,removed=false;
            if(parent!=x.peer.neighbors.end()) {
                const auto p=Pos(i);
                far=std::hypot(p.x-parent->second.x,p.y-parent->second.y)>
                    radioRangeM+0.5;
                removed=age<1300&&!parent->second.roster.count(i);
            }
            if(removed) {
                if(x.missingRosterSince<0)x.missingRosterSince=Now();
            } else x.missingRosterSince=-1;
            if((removed&&Now()-x.missingRosterSince>=1000)||
               (age>1800&&far)||
               (age>4000&&(x.lastLinkProbeRxAt<0||
                Now()-x.lastLinkProbeRxAt>3000))) {
                x.role=3;x.go=-1;x.target=-1;x.stage=0;x.lease=0;
                x.recoveryOldGo=old;x.recoveryTarget=-1;
                x.orphanedAt=Now();x.recoveryAttemptAt=-1;
                x.outageStart=Now();
                Log("LINK_LOSS_DETECTED",i,old,
                    removed?"removed_from_roster":far?"outside_radio_range":
                    "parent_hello_timeout");
            }
        }
        // Transaction failures can also leave a robot partitioned. Arm the
        // same scan/rejoin path used after parent-link loss; otherwise those
        // role-3 branches remain a permanent X in the visualization.
        if(x.role==3&&x.orphanedAt<0) {
            const int old=x.moveSource>=0?x.moveSource:
                x.target>=0?x.target:x.parentGo>=0?x.parentGo:
                x.go>=0?x.go:i;
            x.recoveryOldGo=old;
            x.recoveryTarget=-1;x.recoveryAttemptAt=-1;
            x.orphanedAt=Now();
            if(x.outageStart<0)x.outageStart=Now();
            x.stage=0;x.target=-1;x.go=-1;x.roster.clear();
            Log("RECOVERY_SCAN_ARMED",i,old,"reason=transaction_partition");
        }
        // fixedCluster forbids voluntary changes, not recovery after the
        // current GO link has already been lost.
        // The old GO retains membership until its 5-s STATUS lease expires.
        // Do not join another GO during that interval: an unreachable old GO
        // can otherwise still list this robot when the new GO admits it.
        if(x.role!=3||x.orphanedAt<0||Now()-x.orphanedAt<7000||
           (x.recoveryAttemptAt>=0&&Now()-x.recoveryAttemptAt<1200))return;
        int best=-1;double bestDistance=radioRangeM-2-forecastErrorM;
        const auto p=Pos(i);
        for(const auto& [go,b]:x.peer.neighbors) {
            if(go==i||b.via!=-1||Now()-b.seen>1300||b.capacity<=0||
               b.roster.size()>=static_cast<size_t>(b.capacity))continue;
            const double distance=std::hypot(p.x-b.x,p.y-b.y);
            if(distance<bestDistance){best=go;bestDistance=distance;}
        }
        if(best<0){Log("RECOVERY_SCAN_NO_GO",i,x.recoveryOldGo);return;}
        x.recoveryTarget=best;x.target=best;x.recoveryAttemptAt=Now();
        ++x.proposal;
        Send(i,best,"SJ|"+std::to_string(i)+"|"+
            std::to_string(x.recoveryOldGo)+"|"+std::to_string(p.x)+"|"+
            std::to_string(p.y)+"|"+std::to_string(x.proposal));
        Log("RECOVERY_JOIN_REQUEST",i,best);
    }
    void Hello(int i) {
        LinkMaintenance(i);
        auto& x=r[i];const auto p=Pos(i);
        x.ownObservation={Now(),p.x,p.y,x.epoch};
        if(x.role==1&&!(dropPromotedHello&&
            (phaseC?x.parentGo>=0:i%5==2))) {
            if(u1Snapshot)RefreshSnapshotEpoch(i);
            std::string members;
            for(int member:x.roster)members+=std::to_string(member)+":";
            Broadcast(i,"H|"+std::to_string(i)+"|"+std::to_string(x.epoch)+"|"+
                std::to_string(p.x)+"|"+std::to_string(p.y)+"|"+
                std::to_string(x.capacity)+"|"+members+
                (phaseB?"|"+std::to_string(++x.controlSeq):"")+
                (u1Snapshot?"|"+std::to_string(x.snapshotEpoch):""));
        }
        if(x.role==0&&!dropStatus&&!(staleCandidateStatus&&i%5==2)) {
            int queuedBytes=0;
            if(phaseC)for(const auto& [id,intent]:x.releasedIntent)
                if(intent.deadline>Now())queuedBytes+=intent.bytes;
            int demandCount=0;
            if(phaseC)for(const auto& [id,intent]:x.releasedIntent)
                if(intent.deadline>Now())++demandCount;
            Send(i,x.go,"S|"+std::to_string(i)+"|"+std::to_string(x.epoch)+"|"+
                std::to_string(p.x)+"|"+std::to_string(p.y)+"|"+
                std::to_string(x.deficit)+"|"+std::to_string(x.readyAt)+
                (phaseB?"|"+std::to_string(x.goalX)+"|"+std::to_string(x.goalY)+
                "|"+std::to_string(x.speed):"")+
                (phaseC?"|"+std::to_string(x.canLead?1:0)+"|"+
                    std::to_string(x.maxGoCapacity)+"|"+
                    std::to_string(x.resource)+"|"+
                    std::to_string(queuedBytes)+"|"+
                    std::to_string(x.nextDataTickAt):"")+
                (u1Snapshot?"|"+std::to_string(Now())+"|"+
                    std::to_string(Cm(forecastErrorM))+"|"+
                    std::to_string((queuedBytes>0||x.dataQueue>0)?1:0)+"|"+
                    std::to_string(demandCount):""));
        }
        if(Now()+500<seconds*1000)Simulator::Schedule(MilliSeconds(500),&Engine::Hello,this,i);
    }
    void Release(int owner,int id) {
        const auto& j=jobs.at(id);NS_ABORT_MSG_IF(j.src!=owner,"job delivered to wrong node");
        auto& src=r[owner];
        src.releasedIntent[id]={id,j.dst,j.bytes,j.priority,j.deadline};
        const auto& intent=src.releasedIntent.at(id);
        Log("JOB_RELEASE",owner,intent.dst,"job="+std::to_string(id));
        // Coverage-only still serves the job when its endpoints share a group,
        // but it must not advertise demand to influence topology decisions.
        if(ablateDemand)return;
        const std::string d=(phaseB?"D2|":"D|")+std::to_string(id)+"|"+
            std::to_string(owner)+"|"+std::to_string(intent.dst)+"|"+
            std::to_string(intent.bytes)+"|"+std::to_string(intent.priority)+"|"+
            std::to_string(intent.deadline)+"|"+std::to_string(src.epoch)+
            (phaseB?"|"+std::to_string(++src.demandSeq)+"|2000":"");
        if(src.role==1)ReceiveDemand(owner,Split(d));
        else if(src.role==0)Send(owner,src.go,d);
    }
