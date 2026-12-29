// U2 prepares locally committed offers; U3 will serialize/send them over SD.
    size_t U2ReservedCount(int go,int except=-1)const {
        if(!u2Candidates)return 0;
        size_t count=0;
        const auto& x=r[go];
        for(const auto& [client,until]:x.u2InboundReservations)
            if(client!=except&&until>Now()&&!x.roster.count(client))++count;
        if(u3Transfer)for(const auto& [key,res]:x.u3Reservations)
            if(res.caseId!=3&&res.mover!=except&&res.leaseExpiry>Now()&&
               res.receiverEpoch==x.epoch&&!x.roster.count(res.mover))++count;
        return count;
    }
    void U2Hold(int go,int demandId,const std::string& reason) {
        auto& a=r[go];
        if(a.u2LastHoldAt.count(demandId)&&
           Now()-a.u2LastHoldAt[demandId]<snapshotPeriodMs)return;
        a.u2LastHoldAt[demandId]=Now();
        Log("U2_HOLD",go,demandId,"reason="+reason);
    }
    void ReleaseU2Offer(int go,const std::string& reason) {
        auto& a=r[go];if(!a.u2Offer.active)return;
        const int id=a.u2Offer.demandId;
        if(a.u2Offer.localReservation) {
            // A case-3 ACCEPT may already be at B even if its SD response is
            // lost. Keep the admission precommit through its original lease.
            const bool committed=u4Execute&&a.u2Offer.requestSent&&
                (a.u2Offer.responseAt<0||a.u2Offer.selectedCase==3);
            if(!committed) {
                a.u2InboundReservations.erase(a.u2Offer.dst);
                const int client=a.u2Offer.dst,txn=a.u2Offer.transactionId;
                if(u4Execute&&a.u2Offer.requestSent&&
                   !a.roster.count(client)&&
                   a.admissionProposal.count(client)&&
                   a.admissionProposal[client]==txn) {
                    a.admission.erase(client);
                    a.admissionEpoch.erase(client);
                    a.admissionSource.erase(client);
                    a.admissionProposal.erase(client);
                }
            }
            Log("U2_LOCAL_RESERVE_RELEASE",go,a.u2Offer.dst,
                "demand="+std::to_string(id)+";reason="+reason+
                (committed?";deferred_to_lease=1":""));
        }
        a.u2Offer={};
        Log("U2_OFFER_RELEASE",go,id,"reason="+reason);
    }
    void EvaluateU2Demands(int go) {
        if(!u2Candidates)return;
        if(u3Transfer)ExpireU3Reservations(go);
        auto& a=r[go];if(a.role!=1||a.radioDown)return;
        for(auto it=a.u2InboundReservations.begin();
            it!=a.u2InboundReservations.end();)
            if(it->second<=Now())it=a.u2InboundReservations.erase(it);
            else ++it;
        if(a.u2Offer.active) {
            const auto it=a.peer.demand.find(a.u2Offer.demandId);
            const auto snap=a.peer.snapshots.find(a.u2Offer.remoteGo);
            const bool executing=u4Execute&&a.u4Move.active&&
                a.u4Move.demandId==a.u2Offer.demandId;
            const bool invalid=Now()>=a.u2Offer.leaseExpiry||
                (!executing&&(
                it==a.peer.demand.end()||it->second.deadline<=Now()||
                Now()-it->second.seen>=it->second.ttlMs||
                !a.roster.count(a.u2Offer.src)||
                snap==a.peer.snapshots.end()||
                snap->second.epoch!=a.u2Offer.remoteEpoch||
                SnapshotOwner(go,a.u2Offer.dst)!=a.u2Offer.remoteGo));
            if(invalid)ReleaseU2Offer(go,"lease_demand_or_owner_changed");
            else {
                for(const auto& [id,d]:a.peer.demand)
                    if(id!=a.u2Offer.demandId&&d.deadline>Now()&&
                       Now()-d.seen<d.ttlMs&&a.roster.count(d.src)&&
                       !a.roster.count(d.dst))
                        U2Hold(go,id,"go_offer_lock");
                return;
            }
        }
        if(a.stage!=0) {
            for(const auto& [id,d]:a.peer.demand)
                if(d.deadline>Now()&&Now()-d.seen<d.ttlMs&&
                   a.roster.count(d.src)&&!a.roster.count(d.dst))
                    U2Hold(go,id,"go_transaction_lock");
            return;
        }
        if(u6Arbiter&&(U6OpenInbound(go)>0||!a.u3Pending.empty()||
                       a.u6ImageBusyUntil>Now())) {
            for(const auto& [id,d]:a.peer.demand)
                if(d.deadline>Now()&&Now()-d.seen<d.ttlMs&&
                   a.roster.count(d.src)&&!a.roster.count(d.dst))
                    U2Hold(go,id,"u6_go_radio_lock");
            return;
        }
        struct Prepared {int id=0,owner=-1,priority=0;int64_t deadline=0,
            seen=0;dpgr_integrated::U2BuildResult build;};
        std::vector<Prepared> prepared;
        for(const auto& [id,d]:a.peer.demand) {
            if(d.deadline<=Now()||Now()-d.seen>=d.ttlMs||
               d.epoch!=a.epoch||!a.roster.count(d.src)||
               a.roster.count(d.dst))continue;
            if(u3Transfer&&a.u3RetryAfter.count(id)&&
               a.u3RetryAfter[id]>Now())continue;
            int64_t snapshotAge=-1;
            const int owner=SnapshotOwner(go,d.dst,&snapshotAge);
            if(owner<0) {
                U2Hold(go,id,owner==-2?"owner_conflict":"owner_unknown");
                continue;
            }
            const auto remote=a.peer.snapshots.find(owner);
            if(remote==a.peer.snapshots.end()) {
                U2Hold(go,id,"owner_snapshot_missing");continue;
            }
            if(u6Arbiter) {
                std::string localRoster,remoteRoster;
                for(int member:a.roster) {
                    if(!localRoster.empty())localRoster+=':';
                    localRoster+=std::to_string(member);
                }
                for(const auto& [member,record]:remote->second.members) {
                    if(!remoteRoster.empty())remoteRoster+=':';
                    remoteRoster+=std::to_string(member);
                }
                Log("U7_OWNER_OBSERVED",go,owner,
                    "demand="+std::to_string(id)+
                    ";src="+std::to_string(d.src)+
                    ";dst="+std::to_string(d.dst)+
                    ";owner="+std::to_string(owner)+
                    ";snapshot_age_ms="+std::to_string(snapshotAge)+
                    ";remote_epoch="+std::to_string(remote->second.epoch)+
                    ";remote_seq="+std::to_string(remote->second.seq)+
                    ";local_roster="+localRoster+
                    ";remote_members="+remoteRoster);
            }
            dpgr_integrated::U2Context context;
            context.now=Now();context.sdOneWayMs=sdOneWayMs;
            context.joinMedianMs=joinMedianMs;context.joinP90Ms=joinP90Ms;
            context.clockGuardMs=clockGuardMs;context.rangeM=radioRangeM;
            context.forecastErrorM=forecastErrorM;
            context.dataGoodputKbps=dataGoodputKbps;
            context.relayBufferBytes=u2RelayBufferBytes;
            context.allowDestMove=u8AllowDstMove;
            context.allowCarryRelay=u8AllowCarryRelay;
            auto build=dpgr_integrated::BuildU2Candidates(a,d,remote->second,context);
            if(u6Arbiter) {
                for(const auto& reason:build.rejected)
                    Log("U7_CANDIDATE_REJECT",go,id,
                        "demand="+std::to_string(id)+";"+reason);
                for(const auto& candidate:build.candidates) {
                    auto mover=candidate.oldGo==go?
                        dpgr_integrated::LocalU2Member(a,candidate.mover,Now()):
                        remote->second.members.at(candidate.mover);
                    mover.ageMs+=candidate.oldGo==go?0:
                        Now()-remote->second.generatedAt;
                    const double horizon=(2*sdOneWayMs+clockGuardMs+
                        joinMedianMs)/1000.0+std::max<int64_t>(0,mover.ageMs)/1000.0;
                    const auto projected=dpgr_integrated::ProjectU2(mover,horizon);
                    const double dx=mover.goalX-projected.x,
                        dy=mover.goalY-projected.y;
                    const double heading=std::atan2(dy,dx)*180.0/3.141592653589793;
                    const int64_t expires=std::min<int64_t>(
                        Now()+1500,remote->second.expiresAt);
                    Log("U7_PREDICTION",go,candidate.mover,
                        "demand="+std::to_string(id)+
                        ";case="+std::to_string(candidate.caseId)+
                        ";x="+std::to_string(projected.x)+
                        ";y="+std::to_string(projected.y)+
                        ";heading_deg="+std::to_string(heading)+
                        ";expires_ms="+std::to_string(expires)+
                        ";source="+(candidate.oldGo==go?
                            "local_status_cache":"remote_sd_snapshot"));
                }
            }
            if(build.candidates.empty()) {
                U2Hold(go,id,build.reason+";snapshot_age_ms="+
                    std::to_string(snapshotAge));continue;
            }
            prepared.push_back({id,owner,d.priority,d.deadline,d.seen,
                                std::move(build)});
        }
        if(prepared.empty())return;
        std::stable_sort(prepared.begin(),prepared.end(),
            [this](const Prepared& a,const Prepared& b) {
                const auto& ca=a.build.candidates.front();
                const auto& cb=b.build.candidates.front();
                if(u6Arbiter) {
                    const bool urgentA=a.deadline-ca.conservativeDeliveryAt<=10000;
                    const bool urgentB=b.deadline-cb.conservativeDeliveryAt<=10000;
                    if(urgentA!=urgentB)return urgentA;
                }
                return std::make_tuple(-a.priority,ca.expectedDeliveryAt,
                    ca.disruptionCost,a.deadline,a.seen,a.id,ca.mover)<
                    std::make_tuple(-b.priority,cb.expectedDeliveryAt,
                    cb.disruptionCost,b.deadline,b.seen,b.id,cb.mover);
            });
        auto& first=prepared.front();
        if(u6Arbiter)Log("U6_DEMAND_RANK",go,first.id,
            "slack_ms="+std::to_string(first.deadline-
                first.build.candidates.front().conservativeDeliveryAt)+
            ";priority="+std::to_string(first.priority)+
            ";competing="+std::to_string(prepared.size()));
        const auto& d=a.peer.demand.at(first.id);
        const auto& snapshot=a.peer.snapshots.at(first.owner);
        U2Offer offer;offer.active=true;offer.demandId=first.id;
        offer.src=d.src;offer.dst=d.dst;offer.remoteGo=first.owner;
        offer.remoteEpoch=snapshot.epoch;offer.remoteSeq=snapshot.seq;
        offer.createdAt=Now();
        const bool carries=u5Relay&&std::any_of(first.build.candidates.begin(),
            first.build.candidates.end(),[](const U2Candidate& c){return c.caseId==4;});
        const int64_t custodyMs=carries?
            static_cast<int64_t>(std::ceil(d.bytes*8.0/dataGoodputKbps))+2500:0;
        offer.leaseExpiry=std::min<int64_t>(d.deadline,
            Now()+2*sdOneWayMs+custodyMs+joinP90Ms+clockGuardMs+3000);
        offer.candidates=std::move(first.build.candidates);
        for(const auto& candidate:offer.candidates)
            if(candidate.caseId==3)offer.localReservation=true;
        if(offer.localReservation) {
            a.u2InboundReservations[d.dst]=offer.leaseExpiry;
            Log("U2_LOCAL_RESERVE",go,d.dst,"demand="+
                std::to_string(first.id)+";lease_ms="+
                std::to_string(offer.leaseExpiry));
        }
        a.u2Offer=std::move(offer);
        std::string cases;
        for(const auto& candidate:a.u2Offer.candidates) {
            if(!cases.empty())cases+=":";
            cases+=std::to_string(candidate.caseId)+"-"+
                std::to_string(candidate.mover);
            Log("U2_CANDIDATE",go,candidate.mover,
                "demand="+std::to_string(first.id)+
                ";case="+std::to_string(candidate.caseId)+
                ";old_go="+std::to_string(candidate.oldGo)+
                ";new_go="+std::to_string(candidate.newGo)+
                ";expected_delivery_ms="+
                std::to_string(candidate.expectedDeliveryAt)+
                ";conservative_delivery_ms="+
                std::to_string(candidate.conservativeDeliveryAt)+
                ";predicted_range_m="+
                std::to_string(candidate.predictedRangeM)+
                ";uncertainty_m="+std::to_string(candidate.uncertaintyM));
        }
        Log("U2_OFFER_READY",go,first.owner,
            "demand="+std::to_string(first.id)+
            ";src="+std::to_string(d.src)+
            ";dst="+std::to_string(d.dst)+
            ";priority="+std::to_string(d.priority)+
            ";cases="+cases+
            ";omitted="+std::to_string(first.build.omittedCount)+
            ";snapshot_age_ms="+
            std::to_string(Now()-snapshot.generatedAt)+
            ";lease_ms="+std::to_string(a.u2Offer.leaseExpiry));
        if(u3Transfer)StartU3Transfer(go);
        for(size_t i=1;i<prepared.size();++i)
            U2Hold(go,prepared[i].id,"go_offer_lock");
    }
