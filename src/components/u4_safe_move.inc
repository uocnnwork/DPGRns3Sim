// U4 executes U3's lease using only the old GO's packet-derived local state.
// Case 4 remains parked until U5 supplies a verified custody ACK.
    int U4OutstandingBytes(int go,int mover)const {
        int bytes=0;
        for(const auto& [id,t]:r[go].localTransfers)
            if(t.deadline>Now()&&(t.src==mover||t.dst==mover))bytes+=t.bytes;
        return bytes;
    }
    void U4CustodyConfirmed(int oldGo,int demand,int mover,int txn) {
        auto& m=r[oldGo].u4Move;
        if(!u4Execute||!m.active||m.caseId!=4||m.demandId!=demand||
           m.mover!=mover||m.txn!=txn||Now()>=m.lease)return;
        m.custody=true;
        Log("U4_CUSTODY_READY",oldGo,mover,
            "demand="+std::to_string(demand)+";txn="+std::to_string(txn));
        U4DrainTick(oldGo,txn);
    }
    bool U4CommitAndTargetValid(int oldGo)const {
        const auto& a=r[oldGo];const auto& m=a.u4Move;
        const auto peer=a.peer.neighbors.find(m.newGo);
        if(peer==a.peer.neighbors.end()||peer->second.via!=-1||
           peer->second.epoch!=m.targetEpoch||
           peer->second.seen<m.agreementAt||
           Now()-peer->second.seen>1500||
           peer->second.roster.size()>=static_cast<size_t>(peer->second.capacity))
            return false;
        if(m.caseId==3) {
            const auto it=a.u3Reservations.find({m.newGo,m.txn});
            return it!=a.u3Reservations.end()&&
                it->second.caseId==3&&it->second.mover==m.mover&&
                it->second.leaseExpiry>Now()&&
                it->second.receiverEpoch==a.epoch&&
                it->second.sourceEpoch==m.targetEpoch&&
                peer->second.roster.count(it->second.src)>0;
        }
        const auto& offer=a.u2Offer;
        return offer.active&&offer.accepted&&
            offer.transactionId==m.txn&&
            offer.reservationId==m.reservationId&&
            peer->second.roster.count(offer.dst)>0;
    }
    void U4Arm(int oldGo,int caseId,int demand,int txn,int mover,int newGo,
               int targetEpoch,int64_t start,int64_t end,int64_t lease,
               const std::string& reservation) {
        if(!u4Execute)return;
        auto& a=r[oldGo];
        if(a.role!=1||a.stage!=0||a.radioDown||!a.roster.count(mover)||
           lease<=Now()+clockGuardMs||start>end||end>lease)return;
        a.u4Move={true,true,false,false,caseId,demand,txn,mover,newGo,
                  targetEpoch,lease,start,end,Now(),-1,reservation};
        a.stage=12;a.target=newGo;a.proposal=txn;a.lease=lease;
        Log("U4_FREEZE",oldGo,mover,"case="+std::to_string(caseId)+
            ";demand="+std::to_string(demand)+
            ";txn="+std::to_string(txn)+";lease_ms="+
            std::to_string(lease));
        if(caseId==4&&u5Relay)U5StartCustody(oldGo);
        U4DrainTick(oldGo,txn);
    }
    void U4Stop(int oldGo,int txn,const std::string& reason) {
        auto& a=r[oldGo];auto& m=a.u4Move;
        if(!m.active||m.txn!=txn)return;
        const int mover=m.mover,demand=m.demandId;
        if(a.roster.count(mover)&&a.stage==6)
            Send(oldGo,mover,"U4X|"+std::to_string(oldGo)+"|"+
                std::to_string(txn));
        if(a.stage==12||a.stage==6)a.stage=0;
        m={};++a.hold;a.u3RetryAfter[demand]=Now()+snapshotPeriodMs;
        Log("U4_HOLD",oldGo,mover,"demand="+std::to_string(demand)+
            ";reason="+reason+";unacked_bytes="+
            std::to_string(U4OutstandingBytes(oldGo,mover)));
        if(a.u2Offer.active&&a.u2Offer.transactionId==txn)
            ReleaseU2Offer(oldGo,"u4_"+reason);
    }
    void U4DrainTick(int oldGo,int txn) {
        auto& a=r[oldGo];auto& m=a.u4Move;
        if(!m.active||m.txn!=txn||m.permit)return;
        if(a.role!=1||a.radioDown||a.epoch<1||!a.roster.count(m.mover)||
           Now()+clockGuardMs>=m.lease||Now()>=m.windowEnd) {
            U4Stop(oldGo,txn,"lease_epoch_or_owner");return;
        }
        if(m.caseId==4&&!m.custody) {
            if(Now()%1000<250)Log("U4_WAIT_CUSTODY",oldGo,m.mover,
                "demand="+std::to_string(m.demandId));
        } else {
            const auto peer=a.peer.neighbors.find(m.newGo);
            const auto status=a.peer.status.find(m.mover);
            const bool fresh=U4CommitAndTargetValid(oldGo)&&
                peer!=a.peer.neighbors.end()&&
                status!=a.peer.status.end()&&
                status->second.epoch==a.epoch&&Now()-status->second.seen<=1300;
            const bool covered=fresh&&std::hypot(status->second.x-peer->second.x,
                status->second.y-peer->second.y)+status->second.uncertaintyM<
                radioRangeM-2.0;
            const bool quiescent=LocallyIdleForMove(oldGo,m.mover)&&
                U4OutstandingBytes(oldGo,m.mover)==0;
            if(Now()>=m.windowStart&&fresh&&covered&&quiescent&&
               Now()+joinP10Ms+clockGuardMs+200<m.lease) {
                m.permit=true;a.stage=6;++permits;
                const int64_t slot=Now()+200;
                a.slot=slot;
                Log("U4_PERMIT",oldGo,m.mover,
                    "case="+std::to_string(m.caseId)+
                    ";demand="+std::to_string(m.demandId)+
                    ";txn="+std::to_string(txn)+
                    ";unacked_bytes=0;slot_ms="+std::to_string(slot)+
                    ";lease_ms="+std::to_string(m.lease));
                Send(oldGo,m.mover,"U4M|"+std::to_string(oldGo)+"|"+
                    std::to_string(m.newGo)+"|"+std::to_string(a.epoch)+"|"+
                    std::to_string(m.targetEpoch)+"|"+std::to_string(txn)+"|"+
                    std::to_string(slot)+"|"+std::to_string(m.lease)+"|"+
                    std::to_string(m.caseId)+"|"+std::to_string(m.demandId));
                Simulator::Schedule(MilliSeconds(m.lease-Now()+1),
                    [this,oldGo,txn]() {
                        auto& q=r[oldGo];
                        if(!q.u4Move.active||q.u4Move.txn!=txn)return;
                        if(q.rollbackPending.count(q.u4Move.mover)) {
                            const int64_t until=q.rollbackPending.at(q.u4Move.mover).lease;
                            Simulator::Schedule(MilliSeconds(std::max<int64_t>(1,
                                until-Now()+1000)),[this,oldGo,txn]() {
                                    auto& z=r[oldGo];
                                    if(!z.u4Move.active||z.u4Move.txn!=txn)return;
                                    Log("U4_ROLLBACK_TIMEOUT",oldGo,z.u4Move.mover,
                                        "txn="+std::to_string(txn)+
                                        ";demand="+std::to_string(z.u4Move.demandId));
                                    z.u4Move={};z.stage=0;
                                });
                            return;
                        }
                        if(q.roster.count(q.u4Move.mover))
                            U4Stop(oldGo,txn,"permit_expired_without_detach");
                        else {
                            Log("U4_VERIFY_TIMEOUT",oldGo,q.u4Move.mover,
                                "txn="+std::to_string(txn)+
                                ";demand="+std::to_string(q.u4Move.demandId));
                            q.stage=0;q.u4Move={};
                            if(q.u2Offer.active&&q.u2Offer.transactionId==txn)
                                ReleaseU2Offer(oldGo,"u4_verify_timeout");
                        }
                    });
                return;
            }
        }
        Simulator::Schedule(MilliSeconds(200),&Engine::U4DrainTick,this,oldGo,txn);
    }
    bool HandleU4Control(int at,int sender,const std::vector<std::string>& p) {
        if(!u4Execute||p.empty()||p[0].rfind("U4",0)!=0)return false;
        auto& x=r[at];
        try {
            if(p[0]=="U4M"&&p.size()==10) {
                const int old=std::stoi(p[1]),target=std::stoi(p[2]);
                const int oldEpoch=std::stoi(p[3]),targetEpoch=std::stoi(p[4]);
                const int txn=std::stoi(p[5]),caseId=std::stoi(p[8]);
                const int64_t slot=std::stoll(p[6]),lease=std::stoll(p[7]);
                if(sender!=old||x.role!=0||x.go!=old||x.stage!=0||
                   x.epoch!=oldEpoch||target<0||target>=n||targetEpoch<1||
                   lease<=Now()+joinP10Ms+clockGuardMs||
                   slot<=Now()||slot>=lease||
                   (caseId!=2&&caseId!=3&&caseId!=4))return true;
                // The client's own unsent local-group job is an independent
                // veto; inbound jobs are covered by the old GO's drain.
                const auto known=x.peer.neighbors.find(old);
                for(const auto& [id,d]:x.releasedIntent)
                    if(id!=std::stoi(p[9])&&d.deadline>Now()&&
                       known!=x.peer.neighbors.end()&&
                       known->second.roster.count(d.dst))return true;
                x.target=target;x.moveSource=old;x.proposal=txn;x.lease=lease;
                x.u7ActiveDemand=std::stoi(p[9]);
                x.moveSourceEpoch=oldEpoch;x.moveTargetEpoch=targetEpoch;
                x.activeMoveEpoch=++x.moveEpochCounter;
                x.stage=6;x.slot=slot;x.dataPauseAt=std::max<int64_t>(Now(),slot-100);
                x.dataPauseUntil=lease;
                Log("U4_PERMIT_RX",at,old,"case="+std::to_string(caseId)+
                    ";txn="+std::to_string(txn)+
                    ";demand="+std::to_string(x.u7ActiveDemand));
                Simulator::Schedule(MilliSeconds(slot-Now()),
                    [this,at,old,txn]() {
                        const auto& q=r[at];
                        if(q.role!=0||q.go!=old||q.stage!=6||
                           q.proposal!=txn||Now()>=q.lease)return;
                        Send(at,old,"U4L|"+std::to_string(at)+"|"+
                            std::to_string(q.epoch)+"|"+std::to_string(txn)+"|"+
                            std::to_string(q.activeMoveEpoch));
                        Log("U4_LEAVE_REQUEST",at,old,
                            "txn="+std::to_string(txn)+
                            ";demand="+std::to_string(q.u7ActiveDemand));
                    });
                Simulator::Schedule(MilliSeconds(std::min<int64_t>(
                    lease-Now(),slot-Now()+1200)),[this,at,old,txn]() {
                        auto& q=r[at];
                        if(q.role==0&&q.go==old&&q.stage==6&&q.proposal==txn){
                            q.stage=0;q.target=-1;q.dataPauseAt=-1;
                            q.dataPauseUntil=-1;++q.hold;
                            Log("U4_LEAVE_ACK_TIMEOUT_HOLD",at,old,
                                "txn="+std::to_string(txn)+
                                ";demand="+std::to_string(q.u7ActiveDemand));
                        }
                    });
                return true;
            }
            if(p[0]=="U4L"&&p.size()==5) {
                const int client=std::stoi(p[1]),epoch=std::stoi(p[2]);
                const int txn=std::stoi(p[3]),moveEpoch=std::stoi(p[4]);
                auto& m=x.u4Move;
                if(sender!=client||x.role!=1||x.stage!=6||!m.active||
                   !m.permit||m.txn!=txn||m.mover!=client||x.epoch!=epoch||
                   !x.roster.count(client)||moveEpoch<=x.clientMoveEpoch[client])
                    return true;
                const auto peer=x.peer.neighbors.find(m.newGo);
                const auto status=x.peer.status.find(client);
                const bool ready=Now()>=m.windowStart&&Now()<m.windowEnd&&
                    Now()+joinP10Ms+clockGuardMs<m.lease&&
                    U4CommitAndTargetValid(at)&&
                    peer!=x.peer.neighbors.end()&&peer->second.via==-1&&
                    peer->second.epoch==m.targetEpoch&&
                    peer->second.seen>=m.agreementAt&&
                    Now()-peer->second.seen<=1500&&
                    status!=x.peer.status.end()&&
                    status->second.epoch==x.epoch&&
                    Now()-status->second.seen<=1300&&
                    std::hypot(status->second.x-peer->second.x,
                               status->second.y-peer->second.y)+
                        status->second.uncertaintyM<radioRangeM-2.0&&
                    LocallyIdleForMove(at,client)&&
                    U4OutstandingBytes(at,client)==0&&
                    (m.caseId!=4||m.custody);
                if(!ready) {
                    Send(at,client,"U4X|"+std::to_string(at)+"|"+
                        std::to_string(txn));
                    U4Stop(at,txn,"final_guard");return true;
                }
                x.clientMoveEpoch[client]=moveEpoch;
                m.leaveAckAt=Now();
                Log("U4_LEAVE_ACK",at,client,"txn="+std::to_string(txn)+
                    ";demand="+std::to_string(m.demandId)+
                    ";unacked_bytes=0");
                x.roster.erase(client);
                Send(at,client,"U4LA|"+std::to_string(at)+"|"+
                    std::to_string(epoch)+"|"+std::to_string(txn)+"|"+
                    std::to_string(moveEpoch));
                return true;
            }
            if(p[0]=="U4X"&&p.size()==3) {
                const int old=std::stoi(p[1]),txn=std::stoi(p[2]);
                if(sender==old&&x.role==0&&x.go==old&&x.stage==6&&
                   x.proposal==txn) {
                    x.stage=0;x.target=-1;x.dataPauseAt=-1;
                    x.dataPauseUntil=-1;++x.hold;
                    Log("U4_REJECTED_HOLD",at,old);
                }
                return true;
            }
            if(p[0]=="U4LA"&&p.size()==5) {
                const int old=std::stoi(p[1]),txn=std::stoi(p[3]);
                if(sender!=old||x.role!=0||x.go!=old||x.stage!=6||
                   x.epoch!=std::stoi(p[2])||x.proposal!=txn||
                   x.activeMoveEpoch!=std::stoi(p[4])||Now()>=x.lease)return true;
                x.role=2;x.go=-1;x.outageStart=Now();
                Log("DETACH",at,old,"u4=1;txn="+std::to_string(txn)+
                    ";demand="+std::to_string(x.u7ActiveDemand));
                const int sampled=SampleJoinMs();
                Log("U4_JOIN_PROFILE",at,x.target,"sample_ms="+
                    std::to_string(sampled)+";lease_ms="+
                    std::to_string(x.lease)+";txn="+std::to_string(txn)+
                    ";demand="+std::to_string(x.u7ActiveDemand));
                for(int attempt=0;attempt<3;++attempt)
                    Simulator::Schedule(MilliSeconds(sampled+250*attempt),
                        [this,at,old,txn,attempt]() {
                            auto& q=r[at];
                            if(q.role!=2||q.stage!=6||q.proposal!=txn)return;
                            if(Now()>=q.lease){BeginRollback(at,old,"join_lease_censored");return;}
                            Log(attempt?"U4_JOIN_RETRY":"U4_JOIN",at,q.target,
                                "txn="+std::to_string(txn)+
                                ";demand="+std::to_string(q.u7ActiveDemand));
                            JoinTarget(at,old);
                        });
                Simulator::Schedule(MilliSeconds(x.lease-Now()+1),
                    [this,at,old,txn]() {
                        auto& q=r[at];
                        if(q.role==2&&q.stage==6&&q.proposal==txn)
                            BeginRollback(at,old,"join_lease_censored");
                    });
                return true;
            }
        } catch(const std::exception&) {
            Log("U4_CONTROL_REJECT",at,sender,"reason=parse_error");
        }
        return true;
    }
