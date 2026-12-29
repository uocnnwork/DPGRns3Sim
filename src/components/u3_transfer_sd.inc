// U3 negotiates one selected case over direct GO SD. U4/U5 alone may detach
// or move image bytes; ACCEPT here is an admission reservation, not a permit.
    static uint32_t U3ImageTag(const std::string& value) {
        uint32_t h=2166136261u;
        for(unsigned char ch:value){h^=ch;h*=16777619u;}
        return h;
    }
    dpgr_integrated::U2Context U3Context()const {
        dpgr_integrated::U2Context c;c.now=Now();c.sdOneWayMs=sdOneWayMs;
        c.joinMedianMs=joinMedianMs;c.joinP90Ms=joinP90Ms;
        c.clockGuardMs=clockGuardMs;c.rangeM=radioRangeM;
        c.forecastErrorM=forecastErrorM;c.dataGoodputKbps=dataGoodputKbps;
        c.relayBufferBytes=u2RelayBufferBytes;return c;
    }
    void ExpireU3Reservations(int go) {
        auto& b=r[go];
        for(auto it=b.u3Reservations.begin();it!=b.u3Reservations.end();) {
            const auto& res=it->second;
            const auto neighbor=b.peer.neighbors.find(res.sourceGo);
            const bool stale=res.leaseExpiry<=Now()||
                res.receiverEpoch!=b.epoch||b.role!=1||b.radioDown||
                neighbor==b.peer.neighbors.end()||
                neighbor->second.epoch!=res.sourceEpoch;
            if(stale) {
                Log("U3_TARGET_RESERVE_RELEASE",go,res.mover,
                    "demand="+std::to_string(res.demandId)+
                    ";reservation="+res.reservationId+
                    ";reason=lease_epoch_or_radio");
                it=b.u3Reservations.erase(it);
            } else ++it;
        }
    }
    void U3Respond(int at,int peer,const std::string& wire) {
        NS_ABORT_MSG_IF(wire.size()>768,"U3 response exceeds SD envelope");
        const auto fields=Split(wire);
        if(u6Arbiter&&fields.size()==19)Log("U7_SD_WIRE",at,peer,
            "kind=TRANSFER_RESPONSE;txn="+fields[7]+
            ";demand="+fields[8]+";bytes="+
            std::to_string(wire.size())+";hex="+U7WireHex(wire));
        Log("U3_RESPONSE_TX",at,peer,"bytes="+std::to_string(wire.size())+
            (fields.size()==19?";txn="+fields[7]+";demand="+fields[8]+
            ";status="+fields[9]:""));
        if(u3ResponseExtraDelayMs>0)
            Simulator::Schedule(MilliSeconds(u3ResponseExtraDelayMs),
                [this,at,peer,wire]() {Send(at,peer,wire);});
        else Send(at,peer,wire);
    }
    std::string U3ResponseWire(int at,int peer,int sourceEpoch,int txn,int demand,
                               const std::string& status,int caseId,int mover,
                               const std::string& reservation,int targetGo,
                               int targetEpoch,int64_t earliest,int64_t latest,
                               int64_t lease,const std::string& reason)const {
        return "TRANSFER_RESPONSE|1|"+snapshotRunId+"|"+
            std::to_string(at)+"|"+std::to_string(peer)+"|"+
            std::to_string(sourceEpoch)+"|"+std::to_string(r[at].epoch)+"|"+
            std::to_string(txn)+"|"+std::to_string(demand)+"|"+status+"|"+
            std::to_string(caseId)+"|"+std::to_string(mover)+"|"+reservation+"|"+
            std::to_string(targetGo)+"|"+std::to_string(targetEpoch)+"|"+
            std::to_string(earliest)+"|"+std::to_string(latest)+"|"+
            std::to_string(lease)+"|"+reason;
    }
    void StartU3Transfer(int go) {
        if(!u3Transfer)return;
        auto& a=r[go];auto& offer=a.u2Offer;
        if(!offer.active||offer.requestSent||offer.candidates.empty())return;
        const auto di=a.peer.demand.find(offer.demandId);
        const auto si=a.peer.snapshots.find(offer.remoteGo);
        if(di==a.peer.demand.end()||si==a.peer.snapshots.end()||
           SnapshotOwner(go,offer.dst)!=offer.remoteGo||
           si->second.epoch!=offer.remoteEpoch||
           a.role!=1||a.stage!=0||a.radioDown||
           Now()+2*sdOneWayMs+clockGuardMs>=offer.leaseExpiry) {
            a.u3RetryAfter[offer.demandId]=Now()+snapshotPeriodMs;
            ReleaseU2Offer(go,"u3_pre_send_stale");return;
        }
        const auto& d=di->second;
        const std::string imageId=snapshotRunId+"-"+std::to_string(go)+"-"+
            std::to_string(offer.demandId);
        const std::string imageTag=std::to_string(U3ImageTag(imageId+":"+
            std::to_string(d.bytes)+":"+std::to_string(d.deadline)));
        const auto neighbor=a.peer.neighbors.find(offer.remoteGo);
        if(neighbor==a.peer.neighbors.end()||neighbor->second.via!=-1||
           Now()-neighbor->second.seen>1500) {
            a.u3RetryAfter[offer.demandId]=Now()+snapshotPeriodMs;
            ReleaseU2Offer(go,"u3_no_direct_neighbor");return;
        }
        const int txn=++a.u3NextTransaction;
        std::string head="TRANSFER_REQUEST|1|"+snapshotRunId+"|"+
            std::to_string(go)+"|"+std::to_string(offer.remoteGo)+"|"+
            std::to_string(a.epoch)+"|"+std::to_string(neighbor->second.epoch)+"|"+
            std::to_string(offer.remoteEpoch)+"|"+std::to_string(txn)+"|"+
            std::to_string(offer.leaseExpiry)+"|"+std::to_string(offer.demandId)+"|"+
            std::to_string(d.src)+"|"+std::to_string(d.dst)+"|"+
            std::to_string(d.deadline)+"|"+std::to_string(d.bytes)+"|"+
            std::to_string(d.priority)+"|"+imageId+"|"+imageTag+"|";
        std::string candidates;size_t included=0;
        for(const auto& c:offer.candidates) {
            const auto m=c.oldGo==go?
                dpgr_integrated::LocalU2Member(a,c.mover,Now()):
                si->second.members.at(c.mover);
            const std::string record=std::to_string(c.caseId)+","+
                std::to_string(c.mover)+","+std::to_string(c.oldGo)+","+
                std::to_string(c.newGo)+","+std::to_string(c.earliestDetach)+","+
                std::to_string(m.positionKnown?1:0)+","+
                std::to_string(m.ageMs)+","+std::to_string(m.readyAt)+","+
                std::to_string(Cm(c.predictedRangeM))+","+
                std::to_string(Cm(c.uncertaintyM))+","+
                std::to_string(c.caseId==3&&offer.localReservation?1:0);
            const std::string next=candidates+(candidates.empty()?"":";")+record;
            if(head.size()+next.size()>768)break;
            candidates=next;++included;
        }
        if(included==0) {
            a.u3RetryAfter[offer.demandId]=Now()+snapshotPeriodMs;
            Log("U3_HOLD",go,offer.demandId,"reason=request_oversize");
            ReleaseU2Offer(go,"request_oversize");return;
        }
        if(!U6TakeSdRequestBudget(go,offer.demandId,txn)) {
            ReleaseU2Offer(go,"u6_sd_budget");return;
        }
        offer.candidates.resize(included);
        const std::string wire=head+candidates;
        offer.transactionId=txn;offer.requestSent=true;offer.requestWire=wire;
        if(u4Execute&&offer.localReservation) {
            // This is A's irrevocable, lease-bounded admission for case 3.
            // B may act on ACCEPT before the response reaches A.
            const int client=offer.dst;
            a.admission[client]=offer.leaseExpiry;
            a.admissionEpoch[client]=a.epoch;
            a.admissionSource[client]=offer.remoteGo;
            a.admissionProposal[client]=txn;
            const int64_t lease=offer.leaseExpiry;
            Log("U4_CASE3_PRECOMMIT",go,client,"txn="+std::to_string(txn)+
                ";lease_ms="+std::to_string(lease));
            Simulator::Schedule(MilliSeconds(lease-Now()+1),
                [this,go,client,txn,lease]() {
                    auto& q=r[go];
                    if(!q.roster.count(client)&&q.admission.count(client)&&
                       q.admission[client]==lease&&
                       q.admissionProposal[client]==txn) {
                        q.admission.erase(client);q.admissionEpoch.erase(client);
                        q.admissionSource.erase(client);
                        q.admissionProposal.erase(client);
                        Log("U4_PRECOMMIT_EXPIRED",go,client,
                            "txn="+std::to_string(txn));
                    }
                });
        }
        Log("U3_REQUEST_TX",go,offer.remoteGo,"txn="+std::to_string(txn)+
            ";demand="+std::to_string(offer.demandId)+
            ";candidates="+std::to_string(included)+
            ";bytes="+std::to_string(wire.size())+
            ";lease_ms="+std::to_string(offer.leaseExpiry));
        if(u6Arbiter)Log("U7_SD_WIRE",go,offer.remoteGo,
            "kind=TRANSFER_REQUEST;txn="+std::to_string(txn)+
            ";demand="+std::to_string(offer.demandId)+
            ";bytes="+std::to_string(wire.size())+
            ";hex="+U7WireHex(wire));
        Send(go,offer.remoteGo,wire);
        if(duplicateU3RequestOnce&&!u3RequestDuplicated) {
            u3RequestDuplicated=true;Send(go,offer.remoteGo,wire);
        }
        ScheduleU3ResponseTimeout(go,txn);
    }
    void ScheduleU3ResponseTimeout(int go,int txn) {
        const auto& offer=r[go].u2Offer;
        const int64_t delay=std::max<int64_t>(1000,
            std::min<int64_t>(offer.leaseExpiry-Now(),2*sdOneWayMs+1500));
        Simulator::Schedule(MilliSeconds(delay),[this,go,txn]() {
            auto& x=r[go];auto& a=x.u2Offer;
            if(!a.active||a.transactionId!=txn||a.accepted||
               a.responseAt>=0)return;
            const auto si=x.peer.snapshots.find(a.remoteGo);
            const bool canRetry=a.retryCount==0&&
                Now()+2*sdOneWayMs+clockGuardMs<a.leaseExpiry&&
                x.role==1&&!x.radioDown&&x.stage==0&&
                si!=x.peer.snapshots.end()&&
                si->second.epoch==a.remoteEpoch&&
                SnapshotOwner(go,a.dst)==a.remoteGo;
            if(canRetry&&U6TakeSdRequestBudget(go,a.demandId,txn,true)) {
                ++a.retryCount;
                Log("U3_REQUEST_RETRY",go,a.remoteGo,
                    "txn="+std::to_string(txn)+
                    ";demand="+std::to_string(a.demandId)+
                    ";attempt=2;bytes="+
                    std::to_string(a.requestWire.size()));
                Send(go,a.remoteGo,a.requestWire);
                ScheduleU3ResponseTimeout(go,txn);
                return;
            }
            Log("U3_TIMEOUT",go,a.remoteGo,
                "txn="+std::to_string(txn)+
                ";demand="+std::to_string(a.demandId)+
                ";attempts="+std::to_string(a.retryCount+1));
            x.u3RetryAfter[a.demandId]=std::max<int64_t>(
                x.u3RetryAfter[a.demandId],Now()+2*snapshotPeriodMs);
            ReleaseU2Offer(go,"u3_response_timeout");
        });
    }
    void ProcessU3Request(int at,int sender,const std::vector<std::string>& p,
                          size_t wireBytes) {
        if(!u3Transfer)return;
        if(p.size()!=19||sender<0||p[1]!="1"||p[2]!=snapshotRunId||
           wireBytes>768) {Log("U3_REQUEST_REJECT",at,sender,"reason=format_or_size");return;}
        try {
            const int source=std::stoi(p[3]),target=std::stoi(p[4]),
                sourceEpoch=std::stoi(p[5]),targetEpoch=std::stoi(p[6]),
                txn=std::stoi(p[8]),demand=std::stoi(p[10]),
                src=std::stoi(p[11]),dst=std::stoi(p[12]),
                bytes=std::stoi(p[14]);
            const int64_t snapshotEpoch=std::stoll(p[7]),
                offerLease=std::stoll(p[9]),deadline=std::stoll(p[13]);
            auto& b=r[at];
            if(source!=sender||target!=at||txn<1||demand<0||src<0||dst<0||
               src>=n||dst>=n||bytes<1||
               p[16]!=snapshotRunId+"-"+std::to_string(source)+"-"+
                         std::to_string(demand)||
               p[17]!=std::to_string(U3ImageTag(p[16]+":"+
                         std::to_string(bytes)+":"+std::to_string(deadline)))) {
                Log("U3_REQUEST_REJECT",at,sender,"reason=identity");return;
            }
            const auto key=std::make_pair(source,txn);
            const auto prior=b.u3Reservations.find(key);
            if(prior!=b.u3Reservations.end()&&prior->second.leaseExpiry>Now()&&
               prior->second.sourceEpoch==sourceEpoch) {
                Log("U3_REQUEST_DUPLICATE",at,source,"txn="+std::to_string(txn));
                U3Respond(at,source,prior->second.responseWire);return;
            }
            std::string reason="";U2Candidate chosen;
            auto neighbor=b.peer.neighbors.find(source);
            auto snapshot=b.peer.snapshots.find(source);
            if(b.role!=1||b.radioDown||b.stage!=0||b.u2Offer.active||
               sourceEpoch<1||targetEpoch!=b.epoch||
               snapshotEpoch!=b.snapshotEpoch||
               offerLease<=Now()+sdOneWayMs+clockGuardMs||
               deadline<=Now()||deadline<offerLease||
               neighbor==b.peer.neighbors.end()||neighbor->second.via!=-1||
               neighbor->second.epoch!=sourceEpoch||
               Now()-neighbor->second.seen>1500)reason="epoch_lease_or_radio";
            else if(!b.roster.count(dst)||
                    snapshot==b.peer.snapshots.end()||
                    snapshot->second.expiresAt<=Now()||
                    snapshot->second.members.count(src)==0)
                reason="owner_or_source_snapshot";
            else if(u6Arbiter&&U6OpenInbound(at)>=
                    static_cast<size_t>(u6MaxOpenSd))
                reason="u6_open_sd_limit";
            else if(u6Arbiter&&b.u6ImageBusyUntil>Now())
                reason="u6_image_busy";
            else if(denyU3TargetOnce&&!u3TargetDenied) {
                u3TargetDenied=true;reason="target_denied_injected";
            } else {
                const auto& aSnap=snapshot->second;
                size_t pendingAdmission=0;
                for(const auto& [client,until]:b.admission)
                    if(until>Now()&&!b.roster.count(client))++pendingAdmission;
                auto targetGo=dpgr_integrated::LocalU2Member(b,at,Now());
                auto dest=dpgr_integrated::LocalU2Member(b,dst,Now());
                dpgr_integrated::U2Context ctx=U3Context();
                for(const auto& encoded:Split(p[18],';')) {
                    const auto f=Split(encoded,',');if(f.size()!=11)continue;
                    const int caseId=std::stoi(f[0]),mover=std::stoi(f[1]),
                        oldGo=std::stoi(f[2]),newGo=std::stoi(f[3]);
                    const int64_t earliest=std::stoll(f[4]);
                    const bool commit=f[10]=="1";
                    if(mover<0||mover>=n||earliest>offerLease||
                       f[5]!="1"||std::stoll(f[6])<0||
                       std::stoll(f[6])>12000||
                       std::stoll(f[7])>earliest||
                       (caseId!=2&&caseId!=3&&caseId!=4))continue;
                    bool good=false;double range=0,error=0;
                    if(caseId==3&&mover==dst&&dst!=at&&oldGo==at&&
                       newGo==source&&commit&&dest.positionKnown&&
                       dest.readyAt<=earliest&&!dest.busy&&
                       dest.queuedBytes==0&&dest.demandCount==0&&
                       dpgr_integrated::LocallyQuiescentU2(b,dst,Now())&&
                       dpgr_integrated::RemainingCoveredU2(b,dst,Now(),radioRangeM,2.0)&&
                       aSnap.members.count(source)&&
                       aSnap.members.size()<static_cast<size_t>(aSnap.capacity)) {
                        auto aGo=aSnap.members.at(source);
                        aGo.ageMs+=Now()-aSnap.generatedAt;
                        good=dpgr_integrated::ReachableU2(dest,aGo,ctx,&range,&error);
                    }
                    if((caseId==2||caseId==4)&&oldGo==source&&newGo==at&&
                       ((caseId==2&&mover==src&&src!=source)||
                        (caseId==4&&mover!=src&&mover!=dst&&mover!=source&&
                         bytes<=u2RelayBufferBytes))&&
                       aSnap.members.count(mover)&&targetGo.positionKnown&&
                       targetGo.readyAt<=earliest&&
                       dest.positionKnown&&!dest.busy&&
                       b.roster.size()+U2ReservedCount(at)+pendingAdmission<
                           static_cast<size_t>(b.capacity)) {
                        auto member=aSnap.members.at(mover);
                        member.ageMs+=Now()-aSnap.generatedAt;
                        if(caseId==2||(!member.busy&&member.queuedBytes==0&&
                                      member.demandCount==0))
                            good=dpgr_integrated::ReachableU2(member,targetGo,
                                                               ctx,&range,&error);
                    }
                    if(!good)continue;
                    const int64_t win=std::max<int64_t>(earliest,
                        Now()+sdOneWayMs+clockGuardMs);
                    if(win>=offerLease)continue;
                    const int64_t blobMs=static_cast<int64_t>(std::ceil(
                        bytes*8.0/dataGoodputKbps))+2500;
                    if(win+joinP90Ms+(caseId==4?2:1)*blobMs>=deadline)
                        continue;
                    chosen.caseId=caseId;chosen.mover=mover;
                    chosen.oldGo=oldGo;chosen.newGo=newGo;
                    chosen.earliestDetach=win;break;
                }
                if(chosen.caseId==0)reason="no_target_acceptable_candidate";
            }
            if(!reason.empty()) {
                const auto wire=U3ResponseWire(at,source,sourceEpoch,txn,demand,
                    "HOLD",0,-1,"none",-1,0,0,0,0,reason);
                Log("U3_RESPONSE_HOLD",at,source,"txn="+std::to_string(txn)+
                    ";demand="+std::to_string(demand)+";reason="+reason);
                U3Respond(at,source,wire);return;
            }
            for(const auto& [otherKey,res]:b.u3Reservations)
                if(res.leaseExpiry>Now()&&
                   (res.demandId==demand||res.mover==chosen.mover||
                    res.dst==dst)) {
                    const auto wire=U3ResponseWire(at,source,sourceEpoch,txn,demand,
                        "HOLD",0,-1,"none",-1,0,0,0,0,"target_transaction_lock");
                    Log("U3_RESPONSE_HOLD",at,source,"txn="+std::to_string(txn)+
                        ";demand="+std::to_string(demand)+
                        ";reason=target_transaction_lock");
                    U3Respond(at,source,wire);return;
                }
            const int64_t lease=(u5Relay&&chosen.caseId!=4)?
                std::min<int64_t>({offerLease,deadline,
                    Now()+sdOneWayMs+joinP90Ms+clockGuardMs+3000}):
                std::min<int64_t>(offerLease,deadline);
            const std::string reservation=std::to_string(at)+"-"+
                std::to_string(source)+"-"+std::to_string(txn);
            const int group=chosen.newGo;
            const int groupEpoch=group==at?b.epoch:sourceEpoch;
            auto wire=U3ResponseWire(at,source,sourceEpoch,txn,demand,"ACCEPT",
                chosen.caseId,chosen.mover,reservation,group,groupEpoch,
                chosen.earliestDetach,lease,lease,"ok");
            b.u3Reservations[key]={source,sourceEpoch,demand,src,dst,
                bytes,deadline,
                chosen.caseId,chosen.mover,group,groupEpoch,b.epoch,lease,
                chosen.earliestDetach,lease,reservation,wire};
            if(u4Execute&&(chosen.caseId==2||chosen.caseId==4)) {
                b.admission[chosen.mover]=lease;
                b.admissionEpoch[chosen.mover]=b.epoch;
                b.admissionSource[chosen.mover]=source;
                b.admissionProposal[chosen.mover]=txn;
            }
            Log("U3_TARGET_RESERVE",at,chosen.mover,
                "txn="+std::to_string(txn)+";demand="+std::to_string(demand)+
                ";case="+std::to_string(chosen.caseId)+
                ";lease_ms="+std::to_string(lease));
            Log("U3_RESPONSE_ACCEPT",at,source,"txn="+std::to_string(txn)+
                ";demand="+std::to_string(demand)+
                ";case="+std::to_string(chosen.caseId)+
                ";mover="+std::to_string(chosen.mover));
            U3Respond(at,source,wire);
            if(u4Execute&&chosen.caseId==3)
                U4Arm(at,3,demand,txn,chosen.mover,source,sourceEpoch,
                      chosen.earliestDetach,lease,lease,reservation);
        } catch(const std::exception&) {
            Log("U3_REQUEST_REJECT",at,sender,"reason=parse_error");
        }
    }
    void ResolveU3Pending(int at) {
        auto& b=r[at];b.u3ResolveScheduled=false;
        std::vector<U3PendingRequest> pending;
        for(auto& [key,request]:b.u3Pending)pending.push_back(std::move(request));
        b.u3Pending.clear();
        std::stable_sort(pending.begin(),pending.end(),
            [](const U3PendingRequest& a,const U3PendingRequest& b) {
                return std::make_tuple(-a.priority,a.deadline,a.source,a.transaction)<
                       std::make_tuple(-b.priority,b.deadline,b.source,b.transaction);
            });
        ExpireU3Reservations(at);
        for(const auto& request:pending)
            ProcessU3Request(at,request.source,request.fields,request.wireBytes);
    }
    void ReceiveU3Request(int at,int sender,const std::vector<std::string>& p,
                          size_t wireBytes) {
        if(!u3Transfer)return;
        if(p.size()!=19||sender<0||p[1]!="1"||p[2]!=snapshotRunId||
           wireBytes>768) {Log("U3_REQUEST_REJECT",at,sender,"reason=format_or_size");return;}
        try {
            const int source=std::stoi(p[3]),target=std::stoi(p[4]),
                txn=std::stoi(p[8]),priority=std::stoi(p[15]);
            const int64_t deadline=std::stoll(p[13]);
            if(source!=sender||target!=at||txn<1||priority<0||deadline<=Now()) {
                Log("U3_REQUEST_REJECT",at,sender,"reason=identity_or_deadline");return;
            }
            auto& b=r[at];const auto key=std::make_pair(source,txn);
            if(b.u3Pending.count(key)) {
                Log("U3_REQUEST_DUPLICATE",at,source,
                    "txn="+std::to_string(txn)+";state=pending");return;
            }
            b.u3Pending[key]={p,wireBytes,priority,source,txn,deadline};
            Log("U3_REQUEST_RX",at,source,"txn="+std::to_string(txn)+
                ";demand="+p[10]+";priority="+std::to_string(priority)+
                ";bytes="+std::to_string(wireBytes));
            if(!b.u3ResolveScheduled) {
                b.u3ResolveScheduled=true;
                Simulator::Schedule(MilliSeconds(100),
                                    &Engine::ResolveU3Pending,this,at);
            }
        } catch(const std::exception&) {
            Log("U3_REQUEST_REJECT",at,sender,"reason=parse_error");
        }
    }
    void ReceiveU3Response(int at,int sender,const std::vector<std::string>& p,
                           size_t wireBytes) {
        if(!u3Transfer)return;
        if(p.size()!=19||sender<0||p[1]!="1"||p[2]!=snapshotRunId||
           wireBytes>768) {Log("U3_RESPONSE_REJECT",at,sender,"reason=format_or_size");return;}
        try {
            const int target=std::stoi(p[3]),source=std::stoi(p[4]),
                sourceEpoch=std::stoi(p[5]),targetEpoch=std::stoi(p[6]),
                txn=std::stoi(p[7]),demand=std::stoi(p[8]),
                caseId=std::stoi(p[10]),mover=std::stoi(p[11]),
                targetGroup=std::stoi(p[13]),groupEpoch=std::stoi(p[14]);
            const int64_t start=std::stoll(p[15]),end=std::stoll(p[16]),
                lease=std::stoll(p[17]);
            auto& a=r[at];auto& offer=a.u2Offer;
            const auto neighbor=a.peer.neighbors.find(sender);
            if(sender!=target||source!=at||!offer.active||!offer.requestSent||
               offer.transactionId!=txn||offer.demandId!=demand||
               offer.remoteGo!=sender||sourceEpoch!=a.epoch||
               neighbor==a.peer.neighbors.end()||
               targetEpoch!=neighbor->second.epoch||offer.responseAt>=0) {
                Log("U3_RESPONSE_REJECT",at,sender,"reason=late_duplicate_or_epoch;txn="+
                    std::to_string(txn));return;
            }
            if(p[9]!="ACCEPT") {
                offer.responseAt=Now();offer.selectedCase=0;
                Log("U3_RESPONSE_HOLD_RX",at,sender,"txn="+std::to_string(txn)+
                    ";demand="+std::to_string(demand)+";reason="+p[18]);
                a.u3RetryAfter[demand]=Now()+2*snapshotPeriodMs;
                ReleaseU2Offer(at,"u3_target_"+p[18]);return;
            }
            bool listed=false;
            for(const auto& c:offer.candidates)
                if(c.caseId==caseId&&c.mover==mover&&
                   c.newGo==targetGroup&&start>=c.earliestDetach)listed=true;
            const auto si=a.peer.snapshots.find(sender);
            const auto di=a.peer.demand.find(demand);
            bool valid=listed&&p[12]!="none"&&start<=end&&
                start<=Now()+joinP90Ms&&end==lease&&lease<=offer.leaseExpiry&&
                lease>Now()+clockGuardMs&&groupEpoch>0&&
                ((caseId==3&&targetGroup==at&&groupEpoch==a.epoch)||
                 (caseId!=3&&targetGroup==sender&&
                  groupEpoch==targetEpoch))&&
                a.role==1&&a.stage==0&&!a.radioDown&&
                si!=a.peer.snapshots.end()&&
                si->second.epoch==offer.remoteEpoch&&
                SnapshotOwner(at,offer.dst)==sender&&
                di!=a.peer.demand.end()&&di->second.deadline>Now()&&
                a.roster.count(offer.src)&&
                (caseId!=3||(offer.localReservation&&
                    a.u2InboundReservations.count(offer.dst)&&
                    a.u2InboundReservations.at(offer.dst)>Now()))&&
                (caseId==3||
                    (a.roster.count(mover)&&
                     dpgr_integrated::LocallyQuiescentU2(a,mover,Now())&&
                     dpgr_integrated::RemainingCoveredU2(a,mover,Now(),
                                                          radioRangeM,2.0)));
            if(valid) {
                Robot local=a;
                // A's own case-3 reservation must not make its otherwise
                // available slot appear full during this final recheck.
                local.u2InboundReservations.erase(offer.dst);
                if(caseId==3&&u4Execute)local.admission.erase(offer.dst);
                const auto fresh=dpgr_integrated::BuildU2Candidates(
                    local,di->second,si->second,U3Context());
                valid=false;
                for(const auto& c:fresh.candidates)
                    if(c.caseId==caseId&&c.mover==mover) {valid=true;break;}
            }
            if(!valid) {
                offer.responseAt=Now();offer.selectedCase=caseId;
                Log("U3_RESPONSE_REJECT",at,sender,
                    "reason=stale_offer_or_local_guard;txn="+std::to_string(txn));
                a.u3RetryAfter[demand]=Now()+2*snapshotPeriodMs;
                ReleaseU2Offer(at,"u3_accept_invalidated");return;
            }
            offer.accepted=true;offer.responseAt=Now();
            offer.selectedCase=caseId;offer.selectedMover=mover;
            offer.targetGroup=targetGroup;offer.targetEpoch=groupEpoch;
            offer.windowStart=start;offer.windowEnd=end;
            offer.leaseExpiry=lease;offer.reservationId=p[12];
            if(u4Execute&&caseId!=3&&offer.localReservation) {
                a.u2InboundReservations.erase(offer.dst);
                if(!a.roster.count(offer.dst)&&
                   a.admissionProposal.count(offer.dst)&&
                   a.admissionProposal[offer.dst]==txn) {
                    a.admission.erase(offer.dst);
                    a.admissionEpoch.erase(offer.dst);
                    a.admissionSource.erase(offer.dst);
                    a.admissionProposal.erase(offer.dst);
                }
                offer.localReservation=false;
                Log("U4_PRECOMMIT_RELEASE",at,offer.dst,
                    "txn="+std::to_string(txn)+";reason=case_not_3");
            }
            Log("U3_ACCEPTED",at,mover,"txn="+std::to_string(txn)+
                ";demand="+std::to_string(demand)+
                ";case="+std::to_string(caseId)+
                ";reservation="+p[12]+";window="+
                std::to_string(start)+":"+std::to_string(end)+
                ";lease_ms="+std::to_string(lease));
            if(u4Execute&&caseId!=3)
                U4Arm(at,caseId,demand,txn,mover,sender,targetEpoch,
                      start,end,lease,p[12]);
        } catch(const std::exception&) {
            Log("U3_RESPONSE_REJECT",at,sender,"reason=parse_error");
        }
    }
