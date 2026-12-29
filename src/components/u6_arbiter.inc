// U6 extends the existing two-flow arbiter with per-GO packet-derived locks.
// Neither a GO nor a coverage decision reads the global Job vector or true
// positions of other robots. Independent GOs continue to decide concurrently.
    static std::string U7WireHex(const std::string& wire) {
        static constexpr char digits[]="0123456789abcdef";
        std::string result;result.reserve(wire.size()*2);
        for(unsigned char byte:wire) {
            result.push_back(digits[byte>>4]);
            result.push_back(digits[byte&15]);
        }
        return result;
    }
    size_t U6OpenInbound(int go)const {
        size_t count=0;const auto& x=r[go];
        for(const auto& [key,res]:x.u3Reservations)
            if(res.leaseExpiry>Now()&&res.receiverEpoch==x.epoch)++count;
        return count;
    }
    bool U6TakeSdRequestBudget(int go,int demand,int txn,bool retry=false) {
        if(!u6Arbiter)return true;
        auto& q=r[go].u6SdRequestAt;
        while(!q.empty()&&q.front()+u6SdWindowMs<=Now())q.pop_front();
        if(q.size()>=static_cast<size_t>(u6SdBudget)) {
            const int64_t retryAt=q.front()+u6SdWindowMs;
            Log("U6_SD_BUDGET_HOLD",go,demand,
                "txn="+std::to_string(txn)+";retry="+
                std::to_string(retry?1:0)+";used="+
                std::to_string(q.size())+";limit="+
                std::to_string(u6SdBudget)+";retry_at_ms="+
                std::to_string(retryAt));
            r[go].u3RetryAfter[demand]=std::max<int64_t>(
                r[go].u3RetryAfter[demand],retryAt);
            return false;
        }
        q.push_back(Now());
        Log("U6_SD_BUDGET_USE",go,demand,
            "txn="+std::to_string(txn)+";retry="+
            std::to_string(retry?1:0)+";used="+
            std::to_string(q.size())+";limit="+
            std::to_string(u6SdBudget));
        return true;
    }
    dpgr_integrated::Choice U6GateCoverage(int go,
                                           dpgr_integrated::Choice choice) {
        if(!u6Arbiter)return choice;
        auto& x=r[go];
        if(choice.candidate<0&&!choice.merge) {
            x.u6CoverageKey.clear();x.u6CoverageFirstSeen=-1;
            x.u6CoveragePendingSince=-1;return choice;
        }
        const std::string key=std::to_string(choice.promote?2:choice.merge?3:1)+
            ":"+std::to_string(choice.candidate)+":"+
            std::to_string(choice.target);
        if(key!=x.u6CoverageKey) {
            x.u6CoverageKey=key;x.u6CoverageFirstSeen=Now();
            x.u6CoveragePendingSince=Now();
        }
        std::string reason;
        int activeDemand=-1;
        if(x.u2Offer.active) {
            reason="demand_offer";activeDemand=x.u2Offer.demandId;
        } else if(!x.u3Pending.empty())reason="inbound_request_pending";
        else if(U6OpenInbound(go)>0)reason="inbound_reservation";
        else if(x.u6ImageBusyUntil>Now()) {
            reason="relay_image_in_flight";activeDemand=x.u6ImageDemand;
        } else {
            for(const auto& [id,t]:x.localTransfers)
                if(t.deadline>Now()&&!t.receiverAcked&&
                   (choice.promote||choice.merge||choice.candidate==t.src||
                    choice.candidate==t.dst)) {
                    reason="local_image_in_flight";activeDemand=id;break;
                }
        }
        if(reason.empty()&&!choice.emergency&&
           Now()<x.u6CoverageCooldownUntil)
            reason="coverage_dwell";
        if(reason.empty()&&!choice.emergency&&
           Now()-x.u6CoverageFirstSeen<u6CoverageHysteresisMs)
            reason="candidate_hysteresis";
        const int peer=choice.candidate>=0?choice.candidate:choice.target;
        if(!reason.empty()) {
            const int64_t retry=reason=="coverage_dwell"?
                x.u6CoverageCooldownUntil:reason=="candidate_hysteresis"?
                x.u6CoverageFirstSeen+u6CoverageHysteresisMs:Now()+1000;
            Log("U6_COVERAGE_DEFER",go,peer,
                "reason="+reason+";demand="+std::to_string(activeDemand)+
                ";age_ms="+std::to_string(Now()-x.u6CoveragePendingSince)+
                ";retry_at_ms="+std::to_string(retry)+
                ";candidate="+key);
            return {};
        }
        if(x.u6CoveragePendingSince>=0)
            Log("U6_COVERAGE_RESUME",go,peer,
                "wait_ms="+std::to_string(Now()-x.u6CoveragePendingSince)+
                ";candidate="+key);
        x.u6CoveragePendingSince=-1;
        return choice;
    }
    void U6CoverageStarted(int go,const dpgr_integrated::Choice& choice) {
        if(!u6Arbiter)return;
        auto& x=r[go];
        x.u6CoverageCooldownUntil=Now()+u6CoverageDwellMs;
        x.u6CoverageKey.clear();x.u6CoverageFirstSeen=-1;
        Log("U6_COVERAGE_START",go,
            choice.candidate>=0?choice.candidate:choice.target,
            "dwell_until_ms="+std::to_string(x.u6CoverageCooldownUntil)+
            ";kind="+(choice.merge?"merge":choice.promote?"promote":"reassign"));
    }
    void U6ImageProgress(int go,int demand,int bytes,int64_t deadline) {
        if(!u6Arbiter)return;
        auto& x=r[go];
        const int64_t service=static_cast<int64_t>(std::ceil(
            bytes*8.0/dataGoodputKbps))+2500;
        x.u6ImageBusyUntil=std::min<int64_t>(deadline,
            std::max(x.u6ImageBusyUntil,Now()+2*service));
        x.u6ImageDemand=demand;
    }
    void U6ImageDone(int go,int demand) {
        if(!u6Arbiter)return;
        auto& x=r[go];
        if(x.u6ImageDemand!=demand)return;
        x.u6ImageBusyUntil=Now();x.u6ImageDemand=-1;
        Log("U6_IMAGE_RELEASE",go,demand);
    }
    void U6OnVerifiedArrival(int go,int client,int txn) {
        if(!u6Arbiter)return;
        auto& x=r[go];
        for(auto it=x.u3Reservations.begin();it!=x.u3Reservations.end();) {
            const auto& res=it->second;
            if(res.mover!=client||it->first.second!=txn||
               (res.caseId!=2&&res.caseId!=4)) {++it;continue;}
            U6ImageProgress(go,res.demandId,res.bytes,res.deadline);
            Log("U6_INBOUND_RELEASE",go,client,
                "case="+std::to_string(res.caseId)+
                ";demand="+std::to_string(res.demandId)+
                ";txn="+std::to_string(txn)+
                ";reason=app_verified");
            it=x.u3Reservations.erase(it);
        }
        if(x.u2Offer.active&&x.u2Offer.accepted&&
           x.u2Offer.selectedCase==3&&x.u2Offer.selectedMover==client&&
           x.u2Offer.transactionId==txn) {
            const int id=x.u2Offer.demandId;
            const auto d=x.peer.demand.find(id);
            if(d!=x.peer.demand.end())
                U6ImageProgress(go,id,d->second.bytes,d->second.deadline);
            ReleaseU2Offer(go,"u6_case3_target_arrived");
        }
    }
    void U6OnOldVerified(int go,int client,int txn) {
        if(!u6Arbiter)return;
        auto& x=r[go];
        for(auto it=x.u3Reservations.begin();it!=x.u3Reservations.end();) {
            const auto& res=it->second;
            if(res.caseId!=3||res.mover!=client||it->first.second!=txn) {
                ++it;continue;
            }
            Log("U6_INBOUND_RELEASE",go,client,
                "case=3;demand="+std::to_string(res.demandId)+
                ";txn="+std::to_string(txn)+
                ";reason=old_go_app_verified");
            it=x.u3Reservations.erase(it);
        }
    }
