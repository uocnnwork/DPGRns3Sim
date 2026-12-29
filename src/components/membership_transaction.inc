// Internal component of the single integrated Engine.
    void DecideOnDemand(int go) {
        if(!fixedCluster&&!ablateDemand)DecideOnce(go,true);
    }
    void Decide(int go) {
        DecideOnce(go,false);
        const int interval=phaseC&&(onlineGoals||minimalIdleMove)?1000:5000;
        if(Now()+interval<seconds*1000)
            Simulator::Schedule(MilliSeconds(interval),&Engine::Decide,this,go);
    }
    void DecideOnce(int go,bool demandTriggered=false) {
        auto& a=r[go];
        const auto ownPosition=Pos(go);
        a.ownObservation={Now(),ownPosition.x,ownPosition.y,a.epoch};
        // A fixed topology and a coverage-only policy must not start U2
        // demand-driven transfer negotiations.
        if(u2Candidates&&!fixedCluster&&!ablateDemand)EvaluateU2Demands(go);
        if(fixedCluster)return;
        if(a.role==1&&a.stage==0) {
            if(!phaseC&&(policy=="B3"||policy=="B4"||policy=="B5")&&
               go%5==2&&Now()>=a.readyAt&&a.roster.size()>1) {
                const int old=(go/5)*5;
                auto near=a.peer.neighbors.find(old);
                if(near!=a.peer.neighbors.end()&&Now()-near->second.seen<1300&&
                   near->second.capacity-static_cast<int>(near->second.roster.size())>=3) {
                    double cross=0,local=0;std::set<int> crossFollowers;
                    for(const auto& [jid,d]:a.peer.demand)if(d.epoch==a.epoch&&
                        Now()-d.seen<d.ttlMs) {
                        if(d.dst==old){cross+=d.bytes*d.priority;
                            if(d.src!=go&&a.roster.count(d.src))crossFollowers.insert(d.src);}
                        if(a.roster.count(d.dst))local+=d.bytes*d.priority;
                    }
                    if(a.merging||(crossFollowers.size()>=2&&cross>local*1.2&&cross>1000)) {
                        if(!a.merging)Log("DECISION_MERGE",go,old,
                            "cross="+std::to_string(cross)+";local="+std::to_string(local)+
                            ";source=local_demand_and_neighbor_cache");
                        a.merging=true;
                        MoveNext(go,old);
                    }
                }
            }
            const dpgr_integrated::Context context{go,n,horizonMs,joinMs,
                formationMs,Now(),radioRangeM,forecastErrorM,policy,!ablateDemand,
                minimalIdleMove};
            auto best=phaseC?dpgr_integrated::SelectAdaptive(a,context):
                dpgr_integrated::Select(a,context);
            if(phaseC&&minimalIdleMove) {
                auto candidates=dpgr_integrated::SelectAdaptiveCandidates(a,context);
                if(ablateRole) {
                    if(candidates.demand.promote||candidates.demand.merge)
                        candidates.demand={};
                    if(candidates.coverage.promote||candidates.coverage.merge)
                        candidates.coverage={};
                }
                if(u2Candidates)candidates.demand={};
                const bool hasDemand=candidates.demand.candidate>=0||
                    candidates.demand.merge;
                const bool hasCoverage=candidates.coverage.candidate>=0||
                    candidates.coverage.merge;
                best=hasDemand?candidates.demand:
                    demandOnly?dpgr_integrated::Choice{}:candidates.coverage;
                Log("DECISION_ARBITER",go,best.candidate>=0?best.candidate:best.target,
                    "chosen="+(hasDemand?std::string("demand"):
                    hasCoverage&&!demandOnly?std::string("coverage"):std::string("hold"))+
                    ";trigger="+(demandTriggered?std::string("job"):
                    std::string("periodic"))+
                    ";demand_candidate="+
                    std::to_string(candidates.demand.candidate)+
                    ";coverage_candidate="+
                    std::to_string(candidates.coverage.candidate));
                if(hasDemand&&hasCoverage&&!demandOnly)
                    Log("DECISION_DEFER",go,candidates.coverage.candidate,
                        "reason=go_transaction_lock;selected=demand");
            }
            if(phaseC&&ablateRole&&(best.promote||best.merge))best={};
            if(u6Arbiter)best=U6GateCoverage(go,best);
            if(u2Candidates&&a.u2Offer.active&&
               (best.candidate>=0||best.merge)) {
                Log("DECISION_DEFER",go,
                    best.candidate>=0?best.candidate:best.target,
                    "reason=u2_offer_lock;demand="+
                    std::to_string(a.u2Offer.demandId));
                best={};
            }
            if(a.stage!=0) {
                // A merge transaction was initiated above.
            } else if(phaseC&&best.merge) {
                a.merging=true;a.lastRoleDecisionAt=Now();
                Log(best.replace?"DECISION_REPLACE":"DECISION_MERGE",
                    go,best.target,"score="+std::to_string(best.score)+
                    ";source=local_status_demand_neighbor_cache");
                MoveNext(go,best.target);
                if(a.stage!=0)U6CoverageStarted(go,best);
            } else if(best.candidate>=0) {
                Log("DECISION",go,best.candidate,"policy="+policy+
                    ";kind="+(best.promote?"ADD_GO":"REASSIGN")+
                    ";score="+std::to_string(best.score)+
                    ";emergency="+std::to_string(best.emergency?1:0)+
                    ";reason="+(best.directDemand?"direct_demand":"coverage")+
                    ";source=local_status_demand_neighbor_cache");
                if(best.promote)StartPromote(go,best.candidate);
                else StartMove(go,best.candidate,best.target);
                if(a.stage!=0)U6CoverageStarted(go,best);
            } else Log("DECISION_KEEP",go,-1,
                "policy="+policy+";trigger="+
                (demandTriggered?"job":"periodic")+
                ";source=local_status_demand_neighbor_cache");
        } else if(phaseC&&minimalIdleMove&&a.role==1&&a.stage!=0) {
            Log("DECISION_DEFER",go,a.target,
                "reason=go_transaction_lock;stage="+std::to_string(a.stage));
        }
    }
    void StartPromote(int go,int s) {
        auto& a=r[go];a.stage=1;a.target=s;a.proposal++;a.controlVerified=false;
        if(phaseC)a.promotedChild=s;
        a.verified.clear();
        a.lease=Now()+5500+maxWaitMs;
        SendPrepare(go,s,a.proposal);
        Log("ROLE_PREPARE",go,s);
        const int proposal=a.proposal;
        for(int attempt=1;attempt<=2;++attempt)
            Simulator::Schedule(MilliSeconds(250*attempt),[this,go,s,proposal]() {
                auto& q=r[go];if(q.role==1&&q.stage==1&&q.target==s&&
                    q.proposal==proposal&&Now()<q.lease) {
                    SendPrepare(go,s,proposal);Log("ROLE_PREPARE_RETRY",go,s);
                }
            });
        Simulator::Schedule(MilliSeconds(800),[this,go,s,proposal]() {
            auto& q=r[go];if(q.stage==1&&q.proposal==proposal) {
                q.stage=0;++q.hold;
                if(phaseC)q.failedUntil[s]=Now()+dwellMs;
                Log("ROLE_PREPARE_TIMEOUT_HOLD",go,s);
            }
        });
        Simulator::Schedule(MilliSeconds(5300+maxWaitMs),[this,go,s,proposal]() {
            auto& q=r[go];if(q.target==s&&q.proposal==proposal&&q.stage!=0) {
                if(phaseC&&q.stage==3&&!q.controlVerified) {
                    q.roster.erase(s);
                    Log("PROMOTER_LEASE_EXPIRED",go,s);
                }
                q.stage=0;++q.hold;
                if(phaseC)q.failedUntil[s]=Now()+dwellMs;
                Log("PROMOTION_TIMEOUT_HOLD",go,s);
            }
        });
    }
    void SendPrepare(int go,int s,int proposal) {
        const auto& a=r[go];
        Send(go,s,"P|"+std::to_string(go)+"|"+std::to_string(a.epoch)+"|"+
            std::to_string(proposal)+"|"+std::to_string(a.lease));
    }
    void SendCommit(int go,int s,int proposal) {
        const auto& a=r[go];
        Send(go,s,"C|"+std::to_string(go)+"|"+std::to_string(a.epoch)+"|"+
            std::to_string(proposal)+"|"+std::to_string(a.slot)+"|"+
            std::to_string(a.lease));
    }
    void StartMove(int go,int client,int target) {
        if(target<0||target>=n)return;
        auto& a=r[go];
        if(dpgr_integrated::CanStartMove(a,client,target,Now())!=
           dpgr_integrated::HoldReason::None)return;
        if(a.failedUntil[client]>Now())return;
        a.stage=5;a.target=target;a.proposal++;
        a.moveReservationToken.clear();
        a.lease=Now()+(threePiDirect?
            8*sdOneWayMs+joinMs+maxWaitMs+clockGuardMs+5000:
            3500+maxWaitMs);
        const auto st=a.peer.status.find(client);
        if(st==a.peer.status.end()||Now()-st->second.seen>1300){a.stage=0;++a.hold;return;}
        Send(go,target,"A|"+std::to_string(go)+"|"+std::to_string(client)+"|"+
            std::to_string(a.proposal)+"|"+std::to_string(a.lease)+"|"+
            std::to_string(st->second.x)+"|"+std::to_string(st->second.y)+
            (phaseC?"|"+std::to_string(st->second.vx)+"|"+
                std::to_string(st->second.vy):""));
        Log("ADMISSION_REQUEST",go,client,"target="+std::to_string(target));
        const int proposal=a.proposal;
        if(phaseC)for(int attempt=1;attempt<=3;++attempt)
            Simulator::Schedule(MilliSeconds(220*attempt),
                [this,go,client,target,proposal]() {
                    auto& q=r[go];
                    if(q.role!=1||q.stage!=5||q.target!=target||
                       q.proposal!=proposal||Now()>=q.lease||
                       !q.roster.count(client))return;
                    const auto st=q.peer.status.find(client);
                    if(st==q.peer.status.end()||Now()-st->second.seen>1300)return;
                    Send(go,target,"A|"+std::to_string(go)+"|"+
                        std::to_string(client)+"|"+std::to_string(proposal)+"|"+
                        std::to_string(q.lease)+"|"+std::to_string(st->second.x)+
                        "|"+std::to_string(st->second.y)+"|"+
                        std::to_string(st->second.vx)+"|"+
                        std::to_string(st->second.vy));
                    Log("ADMISSION_RETRY",go,client,
                        "target="+std::to_string(target));
                });
        Simulator::Schedule(MilliSeconds(threePiDirect?
            2*sdOneWayMs+2000:1200),[this,go,proposal,client]() {
            auto& q=r[go];if(q.stage==5&&q.proposal==proposal){q.stage=0;++q.hold;
                // Cool down only the failed demand candidate. A global GO
                // dwell here would also suppress independent coverage work.
                if(phaseC)q.failedUntil[client]=Now()+dwellMs;
                Log("ADMISSION_TIMEOUT_HOLD",go,q.target);}
        });
    }
    bool LocallyIdleForMove(int go,int client) const {
        const auto& a=r[go];
        const auto status=a.peer.status.find(client);
        if(status==a.peer.status.end()||Now()-status->second.seen>1300)
            return false;
        for(const auto& [id,t]:a.localTransfers)
            if(t.deadline>Now()&&(t.src==client||
               (t.dst==client&&!t.receiverAcked)))return false;
        // A pending job to B is not an active A-group transfer. Only local
        // source/destination pairs can have application data in flight via A.
        for(const auto& [id,d]:a.peer.demand)
            if(d.deadline>Now()&&Now()-d.seen<d.ttlMs&&
               (d.src==client||d.dst==client)&&
               a.roster.count(d.src)&&a.roster.count(d.dst))return false;
        return true;
    }
    int UnackedBytesForMove(int go,int client) const {
        int bytes=0;
        for(const auto& [id,t]:r[go].localTransfers)
            if(t.deadline>Now()&&(t.src==client||
               (t.dst==client&&!t.receiverAcked)))bytes+=t.bytes;
        return bytes;
    }
    void ArmMinimalIdleGuard(int go,int client,int target,int proposal,int64_t slot) {
        const int targetEpoch=r[go].peer.neighbors.at(target).epoch;
        Simulator::Schedule(MilliSeconds(slot-Now()-20),
            [this,go,client,target,proposal,slot,targetEpoch]() {
                auto& q=r[go];
                if(q.role!=1||q.stage!=6||q.proposal!=proposal||q.slot!=slot)return;
                const auto peer=q.peer.neighbors.find(target);
                const std::string expected=std::to_string(go)+"-"+
                    std::to_string(client)+"-"+std::to_string(proposal)+"-"+
                    std::to_string(targetEpoch)+"-"+std::to_string(q.lease);
                const bool valid=LocallyIdleForMove(go,client)&&
                    q.roster.count(client)&&peer!=q.peer.neighbors.end()&&
                    Now()-peer->second.seen<=1300&&peer->second.epoch==targetEpoch&&
                    peer->second.capacity>static_cast<int>(peer->second.roster.size())&&
                    q.moveReservationToken==expected&&
                    slot+joinMs+clockGuardMs<q.lease;
                if(valid)return;
                q.stage=0;++q.hold;q.failedUntil[client]=Now()+250;
                Send(go,client,"MX|"+std::to_string(go)+"|"+
                    std::to_string(proposal)+"|"+std::to_string(slot));
                Send(go,target,"SX|"+std::to_string(go)+"|"+
                    std::to_string(client)+"|"+std::to_string(proposal));
                Log("MINIMAL_IDLE_CANCEL_HOLD",go,client,
                    "queue_or_target_changed_before_detach;unacked_bytes="+
                    std::to_string(UnackedBytesForMove(go,client)));
            });
        Simulator::Schedule(MilliSeconds(slot-Now()+joinMs+
            (threePiDirect?2*sdOneWayMs+3000:1500)),
            [this,go,client,proposal]() {
                auto& q=r[go];
                if(q.role==1&&q.stage==6&&q.proposal==proposal) {
                    q.stage=0;++q.hold;q.failedUntil[client]=Now()+2000;
                    Log("MOVE_VERIFY_TIMEOUT_HOLD",go,client);
                }
            });
    }
    void ArmMoveGuard(int go,int client,int target,int proposal,int64_t slot) {
        auto& x=r[go];x.slotDemandGeneration=x.newDemandBySource[client];
        x.slotProbeAckAt=-1;x.slotProbeRejected=false;
        const int64_t probeAt=std::max<int64_t>(Now(),slot-
            (threePiDirect?2*sdOneWayMs+1000:140));
        for(int attempt=0;attempt<3;++attempt) {
            const int64_t sendAt=probeAt+attempt*(threePiDirect?1000:40);
            if(sendAt>=slot-20)break;
            Simulator::Schedule(MilliSeconds(sendAt-Now()),
                [this,go,client,target,proposal,slot]() {
                    const auto& q=r[go];
                    if(q.role!=1||q.stage!=6||q.proposal!=proposal||
                       q.slot!=slot||q.slotProbeAckAt>=0||
                       !q.peer.neighbors.count(target))return;
                    Send(go,target,"SP|"+std::to_string(go)+"|"+
                        std::to_string(client)+"|"+std::to_string(proposal)+"|"+
                        std::to_string(slot)+"|"+std::to_string(q.lease)+"|"+
                        std::to_string(q.peer.neighbors.at(target).epoch));
                });
        }
        const int64_t lead=std::max<int64_t>(threePiDirect?
            2*sdOneWayMs+500:80,clockGuardMs);
        auto revalidate=[this,go,client,target,proposal,slot,probeAt]() {
                    auto& q=r[go];
                    if(q.role!=1||q.stage!=6||q.proposal!=proposal||q.slot!=slot)return;
                    const bool newDemand=q.newDemandBySource[client]!=q.slotDemandGeneration;
                    const bool staleRoute=!q.peer.neighbors.count(target)||
                        Now()-q.peer.neighbors[target].seen>1300;
                    const bool expired=slot+joinMs+clockGuardMs>=q.lease;
                    const bool probeMissing=Now()>=slot-20&&
                        q.slotProbeAckAt<probeAt;
                    if(!newDemand&&!staleRoute&&!expired&&
                       !q.slotProbeRejected&&!probeMissing)return;
                    q.stage=0;++q.hold;q.failedUntil[client]=Now()+250;
                    if(!newDemand)q.readyAt=Now()+std::min(5000,dwellMs);
                    Send(go,client,"MX|"+std::to_string(go)+"|"+
                        std::to_string(proposal)+"|"+std::to_string(slot));
                    Send(go,target,"SX|"+std::to_string(go)+"|"+
                        std::to_string(client)+"|"+std::to_string(proposal));
                    Log("SLOT_CANCELLED_HOLD",go,client,
                        newDemand?"new_demand":staleRoute?"route_stale":
                        expired?"lease_expired":q.slotProbeRejected?
                        "target_rejected":"probe_unanswered");
                    if(newDemand&&Now()+300<seconds*1000) {
                        Log("SLOT_RENEGOTIATE",go,client);
                        Simulator::Schedule(MilliSeconds(300),[this,go,client,target]() {
                            if(r[go].role==1&&r[go].stage==0&&r[go].roster.count(client))
                                StartMove(go,client,target);
                        });
                    }
                };
        if(slot>Now()+lead)Simulator::Schedule(MilliSeconds(slot-Now()-lead),revalidate);
        if(slot>Now()+20)Simulator::Schedule(MilliSeconds(slot-Now()-20),revalidate);
        Simulator::Schedule(MilliSeconds(slot-Now()+joinMs+
            (threePiDirect?2*sdOneWayMs+3000:1500)),
            [this,go,client,proposal]() {
                auto& q=r[go];if(q.role==1&&q.stage==6&&q.proposal==proposal) {
                    q.stage=0;++q.hold;q.failedUntil[client]=Now()+2000;
                    Log("MOVE_VERIFY_TIMEOUT_HOLD",go,client);
                }
            });
    }
    void MoveNext(int go,int target) {
        auto& a=r[go];if(a.role!=1||a.stage!=0||target<0||target>=n||
            !a.peer.neighbors.count(target)||Now()-a.peer.neighbors[target].seen>1300)return;
        if(phaseC) {
            const auto& beacon=a.peer.neighbors.at(target);
            int best=-1;double benefit=0;
            for(int i:a.roster)if(i!=go&&Fresh(a,i)&&!a.verified.count(i)&&
                a.failedUntil[i]<=Now()) {
                const auto& s=a.peer.status.at(i);
                const double oldDist=std::hypot(s.x-Pos(go).x,s.y-Pos(go).y);
                const double newDist=std::hypot(s.x-beacon.x,s.y-beacon.y);
                if(newDist>=radioRangeM-2-forecastErrorM||
                   (!a.merging&&newDist+2>=oldDist))continue;
                const double score=(a.merging?100:0)+oldDist-newDist+
                    (ablateDemand?0:s.deficit*.2);
                if(score>benefit){benefit=score;best=i;}
            }
            if(best>=0){StartMove(go,best,target);return;}
            if(a.merging&&a.roster.size()==1) {
                Log("MERGE_FOLLOWERS_DONE",go,target);RequestDemote(go,target);
            } else if(a.merging)Log("MERGE_PARTIAL_HOLD",go,target);
            else Log("PROMOTION_FOLLOWERS_DONE",go,target);
            return;
        }
        if(enableReplace&&go%5==0)a.merging=true;
        const int base=(go/5)*5;
        for(int i=base+3;i<=base+4&&i<n;i++)if(a.roster.count(i)&&
            Fresh(a,i)&&!a.verified.count(i)&&a.failedUntil[i]<=Now()) {
            const auto p=a.peer.status.at(i);const auto& targetBeacon=a.peer.neighbors.at(target);
            if(std::hypot(p.x-targetBeacon.x,p.y-targetBeacon.y)<radioRangeM-2-forecastErrorM) {
                StartMove(go,i,target);return;
            }
        }
        if(enableReplace&&go%5==0) {
            for(int i:a.roster)if(i!=go&&i!=base+3&&i!=base+4&&
                Fresh(a,i)&&!a.verified.count(i)&&a.failedUntil[i]<=Now()) {
                const auto p=a.peer.status.at(i);
                const auto& b=a.peer.neighbors.at(target);
                if(std::hypot(p.x-b.x,p.y-b.y)<radioRangeM-2-forecastErrorM) {
                    StartMove(go,i,target);return;
                }
            }
        }
        if(enableReplace&&go%5==0&&a.roster.size()==1)a.merging=true;
        if(a.merging&&a.roster.size()==1) {
            Log("MERGE_FOLLOWERS_DONE",go,target);RequestDemote(go,target);
        } else if(a.merging)Log("MERGE_PARTIAL_HOLD",go,target);
        else Log("PROMOTION_FOLLOWERS_DONE",go,target);
    }
    void RequestDemote(int go,int target) {
        auto& x=r[go];
        for(auto it=x.routePins.begin();it!=x.routePins.end();) {
            if(it->second<=Now())it=x.routePins.erase(it);else ++it;
        }
        const auto reason=dpgr_integrated::CanDemote(x,target,Now(),phaseC);
        if(reason!=dpgr_integrated::HoldReason::None) {
            ++x.hold;
            const char* kind="DEMOTE_HOLD";
            if(reason==dpgr_integrated::HoldReason::RoutePinned)kind="DEMOTE_HOLD_ROUTE";
            else if(reason==dpgr_integrated::HoldReason::Followers)kind="DEMOTE_HOLD_CLIENT";
            else if(reason==dpgr_integrated::HoldReason::Dwell)kind="DEMOTE_HOLD_DWELL";
            else if(reason==dpgr_integrated::HoldReason::Cooldown)kind="DEMOTE_HOLD_COOLDOWN";
            else if(reason==dpgr_integrated::HoldReason::ActiveTraffic)kind="DEMOTE_HOLD_TRAFFIC";
            Log(kind,go,target);return;
        }
        x.stage=8;x.target=target;x.lease=Now()+
            (threePiDirect?2*sdOneWayMs+joinMs+5000:2500);
        Send(go,target,"GJ|"+std::to_string(go)+"|"+
            std::to_string(x.peer.neighbors[target].epoch)+"|"+std::to_string(x.lease));
        Log("GO_JOIN_REQUEST",go,target);
        if(phaseC)for(int attempt=1;attempt<=3;++attempt)
            Simulator::Schedule(MilliSeconds(110*attempt),[this,go,target]() {
                const auto& q=r[go];
                if(q.role!=1||q.stage!=8||q.target!=target||
                   Now()>=q.lease||!q.peer.neighbors.count(target)||
                   Now()-q.peer.neighbors.at(target).seen>1300)return;
                Send(go,target,"GJ|"+std::to_string(go)+"|"+
                    std::to_string(q.peer.neighbors.at(target).epoch)+"|"+
                    std::to_string(q.lease));
                Log("GO_JOIN_RETRY",go,target);
            });
        Simulator::Schedule(MilliSeconds(threePiDirect?
            2*sdOneWayMs+2000:500),[this,go,target]() {
            auto& q=r[go];if(q.stage==8&&q.role==1) {
                q.stage=0;++q.hold;Log("GO_JOIN_TIMEOUT_HOLD",go,target);
            }
        });
    }
    int64_t Slot(int go,int client,int target,int64_t lease) {
        dpgr_r0b::Input x;x.nowMs=Now();
        x.windowStartMs=Now()+(threePiDirect?4*sdOneWayMs+3000:150);
        x.windowEndMs=threePiDirect?
            x.windowStartMs+std::max(1000,maxWaitMs+700):
            Now()+std::max(1000,maxWaitMs+700);
        x.leaseEndMs=lease;x.joinBoundMs=joinMs+250;
        x.commitBudgetMs=threePiDirect?2*sdOneWayMs+500:100;
        x.pauseLeadMs=100;x.drainMs=100;x.clockGuardMs=clockGuardMs;
        x.maxWaitMs=(phaseC||policy=="B4"||policy=="B5")?maxWaitMs:0;
        if(phaseC&&r[go].peer.status.count(client))
            x.inFlightBytes=std::min(1000,r[go].peer.status.at(client).queuedBytes);
        std::vector<dpgr_r0b::Flow> flows;
        int64_t nextSend=Now();
        if(phaseC&&r[go].peer.status.count(client)) {
            nextSend=r[go].peer.status.at(client).nextSendAt;
            if(nextSend<=Now())nextSend+=500*((Now()-nextSend)/500+1);
        }
        for(const auto& [jid,d]:r[go].peer.demand)if(!ablateDemand&&d.epoch==r[go].epoch&&
            d.src==client&&d.deadline>Now()&&Now()-d.seen<d.ttlMs) {
            dpgr_r0b::Flow f;f.releaseMs=nextSend;f.deadlineMs=d.deadline;
            f.bytes=d.bytes;f.priority=d.priority;
            bool sourcePath=false;
            if(phaseC) {
                sourcePath=r[go].roster.count(d.dst)>0;
            }
            f.destination=sourcePath?dpgr_r0b::Destination::SourceGroup:
                (d.dst==target||
                (r[go].peer.neighbors.count(target)&&r[go].peer.neighbors.at(target).roster.count(d.dst)))?
                dpgr_r0b::Destination::TargetGroup:dpgr_r0b::Destination::SourceGroup;
            flows.push_back(f);
        }
        auto choice=dpgr_r0b::Select(x,flows);
        if(choice.earliest.timeMs<0)return -1;
        if(phaseC) {
            r[go].slotEarliest=choice.earliest.timeMs;
            r[go].slotLatest=choice.latestMs;
        }
        if(phaseC)Log("SLOT_EVALUATED",go,client,
            "target="+std::to_string(target)+";earliest="+
            std::to_string(choice.earliest.timeMs)+";selected="+
            std::to_string(choice.selected.timeMs)+";latest="+
            std::to_string(choice.latestMs)+";cost_earliest="+
            std::to_string(choice.earliest.cost)+";cost_selected="+
            std::to_string(choice.selected.cost));
        return (phaseC||policy=="B4"||policy=="B5")?
            choice.selected.timeMs:choice.earliest.timeMs;
    }
    void Promote(int s,int old) {
        auto& x=r[s];if(x.role!=0||x.go!=old||x.stage!=2||Now()>=x.lease)return;
        if(phaseC) {
            x.role=2;x.go=-1;x.moveSource=old;x.outageStart=Now();
            Send(s,old,"L|"+std::to_string(s)+"|"+std::to_string(x.epoch));
            Log("PROMOTER_LEAVE_REQUEST",s,old);
            for(int attempt=1;attempt<=3;++attempt)
                Simulator::Schedule(MilliSeconds(250*attempt),[this,s,old]() {
                    auto& q=r[s];if(q.role==2&&q.stage==2&&Now()<q.lease)
                        Send(s,old,"L|"+std::to_string(s)+"|"+
                            std::to_string(q.epoch));
                });
            Simulator::Schedule(MilliSeconds(x.lease-Now()+1),[this,s,old]() {
                auto& q=r[s];if(q.role==2&&q.stage==2) {
                    q.role=3;q.stage=0;
                    Log("PROMOTER_LEAVE_FAILED_PARTITIONED",s,old);
                }
            });
            return;
        }
        Send(s,old,"L|"+std::to_string(s)+"|"+std::to_string(x.epoch));
        x.role=2;x.go=-1;x.outageStart=Now();Log("PROMOTER_DETACH",s,old);
        FinishPromoteFormation(s,old);
    }
    void FinishPromoteFormation(int s,int old) {
        Simulator::Schedule(MilliSeconds(formationMs),[this,s,old]() {
            auto& q=r[s];if(q.role!=2||(phaseC&&q.stage!=11))return;
            const int draw=(seed*31+s*17+Now()/1000)%100;
            if(draw<failurePct){q.role=3;Log("FORMATION_FAILED_PARTITIONED",s,old);return;}
            q.role=1;q.go=s;q.epoch=++q.goEpochCounter;
            q.capacity=phaseC?q.maxGoCapacity:(enableReplace?5:4);
            if(phaseC)q.parentGo=old;
            q.roster.clear();q.roster.insert(s);q.verified.clear();
            q.stage=0;
            q.roleSince=Now();q.readyAt=Now()+dwellMs;q.changes++;
            if(!q.decisionScheduled){q.decisionScheduled=true;
                Simulator::Schedule(MilliSeconds(phaseC&&onlineGoals?1000:5000),
                    &Engine::Decide,this,s);}
            if(q.outageStart>=0){promoterBlackout+=Now()-q.outageStart;q.outageStart=-1;}
            Log("GROUP_UP",s,old,"epoch="+std::to_string(q.epoch));
            if(injectLeaderLoss)
                Simulator::Schedule(MilliSeconds(1500),[this,s,old]() {
                    auto& promoted=r[s];const auto& source=r[old];
                    if(promoted.role==1&&promoted.roster.size()==1&&
                       source.role==1&&source.target==s&&!source.controlVerified) {
                        promoted.role=3;promoted.roster.clear();promoted.go=-1;
                        promoted.stage=0;
                        Log("PARTITIONED",s,old,"no_source_control_after_formation");
                    }
                });
            if(!dropPromotedHello) {
                const auto p=Pos(s);Broadcast(s,"H|"+std::to_string(s)+"|"+
                    std::to_string(q.epoch)+"|"+std::to_string(p.x)+"|"+
                    std::to_string(p.y)+"|"+std::to_string(q.capacity)+"|"+
                    std::to_string(s)+":"+
                    (phaseB?"|"+std::to_string(++q.controlSeq):""));
            }
            Simulator::Schedule(MilliSeconds(200),[this,old,s]() {
                auto& a=r[old];if(a.role!=1||a.stage!=3||a.target!=s)return;
                auto it=a.peer.neighbors.find(s);
                if(it==a.peer.neighbors.end()||Now()-it->second.seen>1300){a.stage=0;++a.hold;return;}
                Send(old,s,"Q|"+std::to_string(old)+"|"+std::to_string(it->second.epoch));
                const int targetEpoch=it->second.epoch;
                for(int attempt=1;attempt<=4;++attempt)
                    Simulator::Schedule(MilliSeconds(230*attempt),
                        [this,old,s,targetEpoch]() {
                            auto& q=r[old];
                            if(q.role!=1||q.stage!=3||q.target!=s||
                               q.controlVerified||!q.peer.neighbors.count(s)||
                               q.peer.neighbors[s].epoch!=targetEpoch||
                               Now()-q.peer.neighbors[s].seen>1300||
                               Now()>=q.lease)return;
                            Send(old,s,"Q|"+std::to_string(old)+"|"+
                                std::to_string(targetEpoch));
                            Log("CONTROL_PROBE_RETRY",old,s);
                        });
            });
        });
    }
    void JoinTarget(int client,int old) {
        auto& x=r[client];if(x.role!=2||x.target<0||Now()>=x.lease)return;
        auto it=x.peer.neighbors.find(x.target);
        if(!phaseB&&(it==x.peer.neighbors.end()||Now()-it->second.seen>1300)) {
            BeginRollback(client,old,"no_fresh_target_hello");return;
        }
        x.epoch=phaseB?x.moveTargetEpoch:it->second.epoch;
        Send(client,x.target,"J|"+std::to_string(client)+"|"+
            std::to_string(x.epoch)+"|"+std::to_string(x.proposal)+"|"+
            std::to_string(x.activeMoveEpoch));
        Simulator::Schedule(MilliSeconds(800),[this,client,old]() {
            auto& q=r[client];if(q.role==2&&q.stage==6)
                BeginRollback(client,old,"target_join_timeout");
        });
    }
    void BeginRollback(int client,int old,const std::string& reason) {
        auto& x=r[client];if(x.role!=2||x.stage!=6)return;
        x.rollbackTarget=x.target;
        // B may already have installed R in its roster while the JA or
        // application PING/PONG failed. Cancel that tentative membership
        // before A asks B whether a safe rollback is possible.
        Send(client,x.rollbackTarget,"JX|"+std::to_string(client)+"|"+
            std::to_string(x.proposal)+"|"+
            std::to_string(x.activeMoveEpoch));
        x.stage=7;x.target=old;x.epoch=x.moveSourceEpoch;
        // The old 1.8 s rollback lease cannot accommodate a GO-to-GO SD
        // roster query/response (about 2*sdOneWayMs in direct-only mode).
        const int64_t rollbackWindow=threePiDirect?
            std::max<int64_t>(1800,2*sdOneWayMs+clockGuardMs+5000):1800;
        x.lease=Now()+rollbackWindow;
        Log("ROLLBACK_REQUEST",client,old,"reason="+reason+
            ";txn="+std::to_string(x.proposal)+
            ";demand="+std::to_string(x.u7ActiveDemand));
        Send(client,old,"RB|"+std::to_string(client)+"|"+
            std::to_string(x.epoch)+"|"+std::to_string(x.proposal)+"|"+
            std::to_string(x.lease)+"|"+std::to_string(x.rollbackTarget)+"|"+
            std::to_string(x.activeMoveEpoch));
        Send(client,old,"MF|"+std::to_string(client)+"|"+std::to_string(x.proposal)+"|"+
            std::to_string(x.activeMoveEpoch));
        for(int retry=1;retry<=4;++retry)
            Simulator::Schedule(MilliSeconds(300*retry),[this,client,old]() {
                auto& q=r[client];if(q.role!=2||Now()>=q.lease)return;
                if(q.stage==7)Send(client,old,"RB|"+std::to_string(client)+"|"+
                    std::to_string(q.epoch)+"|"+std::to_string(q.proposal)+"|"+
                    std::to_string(q.lease)+"|"+std::to_string(q.rollbackTarget)+"|"+
                    std::to_string(q.activeMoveEpoch));
                else if(q.stage==8)Send(client,old,"RBC|"+std::to_string(client)+"|"+
                    std::to_string(q.epoch)+"|"+std::to_string(q.proposal)+"|"+
                    std::to_string(q.activeMoveEpoch));
                else if(q.stage==9)Send(client,old,"PING|"+
                    std::to_string(client)+"|"+std::to_string(q.epoch)+"|"+
                    std::to_string(q.proposal)+"|"+
                    std::to_string(q.activeMoveEpoch),true);
            });
        Simulator::Schedule(MilliSeconds(rollbackWindow),[this,client,old]() {
            auto& q=r[client];if(q.role==2&&(q.stage==7||q.stage==8||q.stage==9)) {
                q.role=3;Log("ROLLBACK_FAILED_PARTITIONED",client,old,
                    "txn="+std::to_string(q.proposal)+
                    ";demand="+std::to_string(q.u7ActiveDemand));
            }
        });
    }
