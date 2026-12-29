// Internal component of the single integrated Engine.
    void OnControl(int at,Ptr<Socket> sock) {
        Address from;
        while(auto pkt=sock->RecvFrom(from)) {
            std::string wire=Body(pkt);
            auto p=Split(wire);if(p.empty())continue;
            auto& x=r[at];
            int sender=-1;
            if(InetSocketAddress::IsMatchingType(from)) {
                const auto address=InetSocketAddress::ConvertFrom(from).GetIpv4();
                for(int k=0;k<n;k++)if(ip[k]==address){sender=k;break;}
            }
            PacketLog("RX",false,sender,at,wire);
            MarkUnicastRx(false,sender,at,wire);
            if(phaseB&&x.radioDown){PacketLog("DROP",false,sender,at,wire,0,"radio_down");continue;}
            if(u1Snapshot&&p[0]=="GS") {
                ReceiveSnapshot(at,sender,p,wire.size());continue;
            }
            if(u3Transfer&&p[0]=="TRANSFER_REQUEST") {
                ReceiveU3Request(at,sender,p,wire.size());continue;
            }
            if(u3Transfer&&p[0]=="TRANSFER_RESPONSE") {
                ReceiveU3Response(at,sender,p,wire.size());continue;
            }
            if(u5Relay&&HandleU5Control(at,sender,p))continue;
            if(u4Execute&&HandleU4Control(at,sender,p))continue;
            if(phaseB&&p[0]=="GH"&&p.size()==10) {
                if(x.role!=1||sender<0||sender==at||
                   !x.peer.neighbors.count(sender)||x.peer.neighbors[sender].via!=-1||
                   Now()-x.peer.neighbors[sender].seen>1500)continue;
                const int origin=std::stoi(p[1]),seq=std::stoi(p[3]),ttl=std::stoi(p[9]);
                if(origin<0||origin>=n||origin==at||seq<0||ttl<1)continue;
                const int key=origin*1000000+seq;
                if(x.seenControl.count(key)&&Now()-x.seenControl[key]<5000)continue;
                x.seenControl[key]=Now();
                const auto old=x.peer.neighbors.find(origin);
                if(old==x.peer.neighbors.end()||old->second.via!=-1||
                   Now()-old->second.seen>1500) {
                    x.peer.neighbors[origin]={Now(),std::stod(p[4]),std::stod(p[5]),
                        std::stoi(p[2]),std::stoi(p[6]),sender};
                    x.dataRoutes[origin]={sender,std::stoi(p[2]),Now()};
                    for(const auto& member:Split(p[7],':'))
                        if(!member.empty())x.peer.neighbors[origin].roster.insert(std::stoi(member));
                    Log("GO_ROUTE_LEARNED",at,origin,"via="+std::to_string(sender));
                }
                if(relayControl&&ttl>1)Broadcast(at,"GH|"+p[1]+"|"+p[2]+"|"+p[3]+"|"+
                    p[4]+"|"+p[5]+"|"+p[6]+"|"+p[7]+"|"+p[8]+"|"+
                    std::to_string(ttl-1));
                continue;
            }
            if(phaseB&&p[0]=="CF"&&p.size()>=9) {
                if(x.role!=1||sender<0||sender==at||
                   !x.peer.neighbors.count(sender)||x.peer.neighbors[sender].via!=-1||
                   Now()-x.peer.neighbors[sender].seen>1500)continue;
                const int origin=std::stoi(p[1]),target=std::stoi(p[2]),
                    seq=std::stoi(p[3]),ttl=std::stoi(p[4]),epoch=std::stoi(p[5]),
                    targetEpoch=std::stoi(p[6]);
                if(origin<0||origin>=n||target<0||target>=n||seq<0||ttl<1)continue;
                const int key=origin*1000000+seq;
                if(x.seenControl.count(key)&&Now()-x.seenControl[key]<10000)continue;
                x.seenControl[key]=Now();
                auto known=x.peer.neighbors.find(origin);
                if(origin!=sender&&(known==x.peer.neighbors.end()||
                    known->second.epoch!=epoch||Now()-known->second.seen>2000)) {
                    PacketLog("DROP",false,sender,at,wire,0,"stale_origin_epoch");continue;
                }
                if(at!=target) {
                    if(!relayControl||ttl<=1) {
                        PacketLog("DROP",false,sender,at,wire,0,"hop_limit");continue;
                    }
                    if(!FloodAllowed(at)) {
                        PacketLog("DROP",false,sender,at,wire,0,"flood_rate_limit");continue;
                    }
                    if(p[7]=="A"&&p.size()>=14) {
                        const int proposal=std::stoi(p[10]);
                        const int64_t until=std::stoll(p[11]);
                        if(until>Now()) {
                            x.routePins[{origin,proposal}]=until;
                            Log("ROUTE_PIN_ACCEPTED",at,origin,
                                "target="+std::to_string(target)+
                                ";proposal="+std::to_string(proposal));
                        }
                    } else if(p[7]=="VF"&&p.size()>=11) {
                        const int proposal=std::stoi(p[9]);
                        if(x.routePins.erase({target,proposal}))
                            Log("ROUTE_PIN_RELEASED",at,target,
                                "proposal="+std::to_string(proposal));
                    }
                    p[4]=std::to_string(ttl-1);
                    std::string fwd=p[0];for(size_t k=1;k<p.size();k++)fwd+='|'+p[k];
                    Broadcast(at,fwd);
                    Log("GO_CONTROL_RELAY",at,target,"origin="+std::to_string(origin)+
                        ";seq="+std::to_string(seq));
                    continue;
                }
                if(x.epoch!=targetEpoch) {
                    PacketLog("DROP",false,sender,at,wire,0,"stale_target_epoch");continue;
                }
                wire=p[7];for(size_t k=8;k<p.size();k++)wire+='|'+p[k];
                p=Split(wire);
                Log("GO_CONTROL_DELIVERED",at,origin,"seq="+std::to_string(seq));
            }
            if(phaseB&&p[0]=="PBR"&&p.size()==3) {
                if(x.role==1){Log("CONTROL_PROBE_RECEIVED",at,std::stoi(p[1]),
                    "nonce="+p[2]);Send(at,std::stoi(p[1]),"PBA|"+
                    std::to_string(at)+"|"+p[2]);}
                continue;
            }
            if(phaseB&&p[0]=="PBA"&&p.size()==3) {
                if(x.role==1) {
                    Log("CONTROL_PROBE_ACK",at,std::stoi(p[1]),"nonce="+p[2]);
                }
                continue;
            }
            if(phaseC&&p[0]=="SP"&&p.size()==7) {
                const int old=std::stoi(p[1]),client=std::stoi(p[2]);
                const int proposal=std::stoi(p[3]);
                const int64_t slot=std::stoll(p[4]),lease=std::stoll(p[5]);
                size_t reserved=0;
                for(const auto& [candidate,until]:x.admission)
                    if(candidate!=client&&until>Now()&&!x.roster.count(candidate))++reserved;
                reserved+=U2ReservedCount(at,client);
                const bool valid=x.role==1&&x.epoch==std::stoi(p[6])&&
                    x.admission.count(client)&&x.admission[client]==lease&&
                    x.admissionEpoch.count(client)&&x.admissionEpoch[client]==x.epoch&&
                    x.admissionSource[client]==old&&x.admissionProposal[client]==proposal&&
                    x.roster.size()+reserved<static_cast<size_t>(x.capacity)&&
                    slot+joinMs+clockGuardMs<lease;
                if(x.role==1) {
                    // A relay may rebroadcast SP in the same simulator tick.
                    // Delay the reply so the relay and SPA do not collide.
                    const std::string reply="SPA|"+std::to_string(at)+"|"+p[2]+
                        "|"+p[3]+"|"+p[4]+"|"+p[5]+"|"+(valid?"1":"0");
                    Simulator::Schedule(MilliSeconds(12+(at*7+old*11)%19),
                        [this,at,old,reply]() {
                            if(r[at].role==1)Send(at,old,reply);
                        });
                }
                Log(valid?"SLOT_RECHECK_OK":"SLOT_RECHECK_REJECT",at,client);
                continue;
            }
            if(phaseC&&p[0]=="SPA"&&p.size()==7) {
                const int target=std::stoi(p[1]);
                if(x.role==1&&x.stage==6&&x.target==target&&
                   x.proposal==std::stoi(p[3])&&x.slot==std::stoll(p[4])&&
                   x.lease==std::stoll(p[5])) {
                    x.slotProbeRejected=p[6]!="1";
                    if(!x.slotProbeRejected)x.slotProbeAckAt=Now();
                    Log(x.slotProbeRejected?"SLOT_RECHECK_DENIED":"SLOT_RECHECK_CONFIRMED",
                        at,target,"client="+p[2]);
                }
                continue;
            }
            if(phaseC&&(onlineGoals||n4Workload)&&p[0]=="LS"&&p.size()==3) {
                const int go=std::stoi(p[1]);
                if(x.role==0&&x.go==go&&x.epoch==std::stoi(p[2])&&
                   sender==go) {
                    x.lastLinkProbeRxAt=Now();
                    const auto pos=Pos(at);
                    Send(at,go,"LR|"+std::to_string(at)+"|"+p[2]+"|"+
                        std::to_string(pos.x)+"|"+std::to_string(pos.y));
                }
                continue;
            }
            if(phaseC&&(onlineGoals||n4Workload)&&p[0]=="LR"&&p.size()==5) {
                const int client=std::stoi(p[1]);
                if(x.role==1&&client>=0&&client<n&&sender==client&&
                   x.roster.count(client)&&x.epoch==std::stoi(p[2])) {
                    x.lastClientContactAt[client]=Now();
                    Log("LINK_PROBE_OK",at,client);
                }
                continue;
            }
            if(phaseC&&(onlineGoals||n4Workload)&&p[0]=="SJ"&&p.size()==6) {
                const int client=std::stoi(p[1]),old=std::stoi(p[2]);
                if(x.role!=1||client<0||client>=n||sender!=client||
                   old<0||old>=n||std::hypot(std::stod(p[3])-Pos(at).x,
                   std::stod(p[4])-Pos(at).y)>=radioRangeM-2-forecastErrorM||
                    (!x.roster.count(client)&&
                    x.roster.size()+U2ReservedCount(at,client)>=
                        static_cast<size_t>(x.capacity)))continue;
                const auto previous=x.peer.neighbors.find(old);
                if(old!=at&&previous!=x.peer.neighbors.end()&&
                   Now()-previous->second.seen<1300&&
                   previous->second.roster.count(client)) {
                    Log("RECOVERY_WAIT_OLD_LEASE",at,client);continue;
                }
                x.admissionProposal.erase(client);
                const int64_t admittedAt=Now();
                x.recoveryPending[client]=admittedAt+2500;
                const std::string reply="SJA|"+std::to_string(at)+"|"+
                    std::to_string(x.epoch)+"|"+p[5];
                // A recovery request reserves a place. It is not yet group
                // membership: the client may never receive this response.
                // Retry within the reservation to avoid a periodic MAC
                // collision leaving a robot stranded at the same phase.
                for(int delay:{0,220,570})
                    Simulator::Schedule(MilliSeconds(delay),
                        [this,at,client,admittedAt,reply]() {
                            const auto& go=r[at];
                            const auto pending=go.recoveryPending.find(client);
                            if(go.role==1&&pending!=go.recoveryPending.end()&&
                               pending->second==admittedAt+2500&&
                               !go.roster.count(client))
                                Send(at,client,reply);
                        });
                Log("RECOVERY_ADMISSION",at,client);
                Simulator::Schedule(MilliSeconds(2500),
                    [this,at,client,admittedAt]() {
                        auto& go=r[at];
                        if(!go.recoveryPending.count(client)||
                           go.recoveryPending[client]!=admittedAt+2500)return;
                        const auto status=go.peer.status.find(client);
                        if(go.role==1&&go.roster.count(client)&&
                           (status==go.peer.status.end()||
                            status->second.seen<admittedAt)) {
                            go.roster.erase(client);
                            go.peer.status.erase(client);
                            Log("RECOVERY_ADMISSION_EXPIRED",at,client);
                        }
                        go.recoveryPending.erase(client);
                    });
                continue;
            }
            if(phaseC&&(onlineGoals||n4Workload)&&p[0]=="SJA"&&p.size()==4) {
                const int target=std::stoi(p[1]);
                if(x.role!=3||x.recoveryTarget!=target||sender!=target||
                   x.proposal!=std::stoi(p[3]))continue;
                x.role=2;x.stage=6;x.target=target;x.epoch=std::stoi(p[2]);
                x.moveSource=-1;
                Send(at,target,"PING|"+std::to_string(at)+"|"+p[2],true);
                for(int attempt=1;attempt<=3;++attempt)
                    Simulator::Schedule(MilliSeconds(300*attempt),
                        [this,at,target]() {
                            const auto& q=r[at];
                            if(q.role==2&&q.stage==6&&q.target==target&&
                               q.orphanedAt>=0)
                                Send(at,target,"PING|"+std::to_string(at)+"|"+
                                    std::to_string(q.epoch),true);
                        });
                // The GO drops an unverified reservation after 2.5 s. Stay
                // in the joining state until then so a lost PONG cannot
                // briefly turn an owned client into a partitioned robot.
                Simulator::Schedule(MilliSeconds(3000),[this,at,target]() {
                    auto& q=r[at];
                    if(q.role==2&&q.stage==6&&q.target==target&&
                       q.orphanedAt>=0) {
                        q.role=3;q.stage=0;q.target=-1;q.recoveryTarget=-1;
                        q.recoveryAttemptAt=Now();
                        Log("RECOVERY_VERIFY_TIMEOUT",at,target);
                    }
                });
                continue;
            }
            if(p[0]=="H"&&(p.size()==7||(phaseB&&p.size()==8)||
                (u1Snapshot&&p.size()==9))) {
                int peer=std::stoi(p[1]);if(peer<0||peer>=n||peer==at)continue;
                if(u1Snapshot&&sender!=peer)continue;
                if(phaseB&&((x.role==0&&peer!=x.go)||
                   (x.role==2&&peer!=x.target))) {
                    PacketLog("DROP",false,peer,at,wire,0,"foreign_go_not_associated");
                    continue;
                }
                if(u1Snapshot&&x.role==1) {
                    auto cached=x.peer.snapshots.find(peer);
                    if(cached!=x.peer.snapshots.end()&&
                       cached->second.epoch!=std::stoll(p[8])) {
                        x.peer.snapshots.erase(cached);
                        x.peer.snapshotParts.erase(peer);
                        Log("SNAPSHOT_SD_EXPIRE",at,peer,"reason=hello_epoch_changed");
                    }
                }
                x.peer.neighbors[peer]={Now(),std::stod(p[3]),std::stod(p[4]),
                    std::stoi(p[2]),std::stoi(p[5]),-1};
                if(u1Snapshot&&p.size()==9)
                    x.peer.neighbors[peer].snapshotEpoch=std::stoll(p[8]);
                if(phaseB&&x.role==1)x.dataRoutes[peer]={peer,std::stoi(p[2]),Now()};
                for(const auto& member:Split(p[6],':'))
                    if(!member.empty())x.peer.neighbors[peer].roster.insert(std::stoi(member));
                Log("HELLO_RECEIVED",at,peer,"epoch="+p[2]+";source=radio");
                if(x.role==1) {
                    if(phaseB&&p.size()>=8)Broadcast(at,"GH|"+p[1]+"|"+p[2]+"|"+p[7]+"|"+
                        p[3]+"|"+p[4]+"|"+p[5]+"|"+p[6]+"|0|"+
                        std::to_string(relayHopLimit));
                    else if(!phaseB)Broadcast(at,"RH|"+std::to_string(at)+"|"+
                        p[1]+"|"+p[2]+"|"+p[3]+"|"+p[4]+"|"+p[5]+"|"+p[6]);
                }
            } else if(p[0]=="RH"&&p.size()==8) {
                if(x.role!=1)continue;
                int via=std::stoi(p[1]),peer=std::stoi(p[2]);
                if(via<0||via>=n||peer<0||peer>=n||peer==at||via==at||
                   !x.peer.neighbors.count(via)||x.peer.neighbors[via].via!=-1||
                   Now()-x.peer.neighbors[via].seen>1300)continue;
                auto current=x.peer.neighbors.find(peer);
                if(current!=x.peer.neighbors.end()&&current->second.via==-1&&
                   Now()-current->second.seen<1300)continue;
                const bool newlyLearned=current==x.peer.neighbors.end()||
                    current->second.via!=via||current->second.epoch!=std::stoi(p[3]);
                x.peer.neighbors[peer]={Now(),std::stod(p[4]),std::stod(p[5]),
                    std::stoi(p[3]),std::stoi(p[6]),via};
                for(const auto& member:Split(p[7],':'))
                    if(!member.empty())x.peer.neighbors[peer].roster.insert(std::stoi(member));
                if(newlyLearned)Log("GO_ROUTE_LEARNED",at,peer,"via="+std::to_string(via));
            } else if(p[0]=="R"&&p.size()>=4) {
                int target=std::stoi(p[1]);
                if(x.role!=1||target<0||target>=n||target==at||
                   !x.peer.neighbors.count(target)||x.peer.neighbors[target].via!=-1||
                   Now()-x.peer.neighbors[target].seen>1300)continue;
                std::string inner=p[3];
                for(size_t k=4;k<p.size();++k)inner+='|'+p[k];
                if(p[3]=="A"&&p.size()>=9) {
                    const int origin=std::stoi(p[2]),proposal=std::stoi(p[6]);
                    const int64_t until=std::stoll(p[7]);
                    if(until>Now()) {
                        x.routePins[{origin,proposal}]=until;
                        Log("ROUTE_PIN_ACCEPTED",at,origin,
                            "target="+std::to_string(target)+";proposal="+std::to_string(proposal));
                    }
                } else if(p[3]=="VF"&&p.size()>=6) {
                    const int origin=target,proposal=std::stoi(p[5]);
                    if(x.routePins.erase({origin,proposal}))
                        Log("ROUTE_PIN_RELEASED",at,origin,
                            "proposal="+std::to_string(proposal));
                }
                Send(at,target,inner);
                Log("GO_CONTROL_RELAY",at,target,"origin="+p[2]);
            } else if(p[0]=="S"&&(p.size()==7||(phaseB&&p.size()==10)||
                (phaseC&&(p.size()==15||(u1Snapshot&&p.size()==19))))) {
                int peer=std::stoi(p[1]);if(peer<0||peer>=n||x.role!=1||
                    (u1Snapshot&&sender!=peer)||!x.roster.count(peer)||
                    std::stoi(p[2])!=x.epoch)continue;
                Status next{Now(),std::stod(p[3]),std::stod(p[4]),0,0,
                    std::stoi(p[2]),std::stoi(p[5]),std::stoll(p[6])};
                if(phaseB&&p.size()>=10) {
                    next.goalX=std::stod(p[7]);next.goalY=std::stod(p[8]);
                    next.goalSpeed=std::stod(p[9]);
                }
                if(phaseC&&p.size()>=15) {
                    next.canLead=std::stoi(p[10])!=0;
                    next.maxGoCapacity=std::stoi(p[11]);
                    next.resource=std::stoi(p[12]);
                    next.queuedBytes=std::stoi(p[13]);
                    next.nextSendAt=std::stoll(p[14]);
                }
                if(u1Snapshot&&p.size()==19) {
                    next.observedAt=std::stoll(p[15]);
                    next.uncertaintyM=Metres(p[16]);
                    next.busy=std::stoi(p[17])!=0;
                    next.demandCount=std::stoi(p[18]);
                    if(next.observedAt>Now()+clockGuardMs||
                       Now()-next.observedAt>1500)continue;
                } else next.observedAt=Now();
                auto prior=x.peer.status.find(peer);
                if(prior!=x.peer.status.end()&&prior->second.seen>=0&&
                   Now()>prior->second.seen&&Now()-prior->second.seen<2000) {
                    const double dt=(Now()-prior->second.seen)/1000.0;
                    next.vx=(next.x-prior->second.x)/dt;
                    next.vy=(next.y-prior->second.y)/dt;
                }
                x.peer.status[peer]=next;
                x.lastClientContactAt[peer]=Now();
                x.recoveryPending.erase(peer);
                Log("STATUS_RECEIVED",at,peer,"epoch="+p[2]+";source=radio");
            } else if(p[0]=="D"||p[0]=="D2")ReceiveDemand(at,p);
            else if(p[0]=="P"&&p.size()==5) {
                int go=std::stoi(p[1]),epoch=std::stoi(p[2]),id=std::stoi(p[3]);
                if(x.role==0&&x.stage!=0&&Now()>=x.lease)x.stage=0;
                if(x.role==0&&x.go==go&&x.epoch==epoch&&x.stage==1&&
                   x.proposal==id&&Now()<x.lease) {
                    Send(at,go,"PA|"+std::to_string(at)+"|"+p[3]);
                    Log("ROLE_PREPARE_DUP",at,go);continue;
                }
                if(x.role==0&&x.go==go&&x.epoch==epoch&&x.stage==1&&
                   Now()<x.lease&&std::stoll(p[4])>Now()+formationMs+1200) {
                    if(id<x.proposal) {
                        Log("ROLE_LOCK_PREEMPT",at,go,
                            "old="+std::to_string(x.proposal)+";new="+p[3]);
                        x.stage=0;
                    } else {
                        Log("ROLE_LOCK_REJECT",at,go,"larger_proposal="+p[3]);
                        continue;
                    }
                }
                if(x.role!=0||x.go!=go||x.epoch!=epoch||
                   (phaseC?(!x.canLead||x.resource<20||x.maxGoCapacity<2):at%5!=2)||
                   noCapability||noPin||
                   x.stage!=0||Now()<x.readyAt||
                   std::stoll(p[4])<Now()+formationMs+1200) {
                    Log("ROLE_LOCK_REJECT",at,go,"proposal="+p[3]);continue;
                }
                x.stage=1;x.proposal=id;x.lease=std::stoll(p[4]);
                if(dropPrepareAckOnce&&!prepareAckDropped) {
                    prepareAckDropped=true;Log("ROLE_PREPARE_ACK_DROPPED",at,go);
                } else {
                    Send(at,go,"PA|"+std::to_string(at)+"|"+p[3]);
                    Log("ROLE_PREPARE_ACK",at,go);
                }
            } else if(p[0]=="PA"&&p.size()==3) {
                int s=std::stoi(p[1]);if(x.role!=1||x.stage!=1||x.target!=s||
                    x.proposal!=std::stoi(p[2]))continue;
                int64_t slot=Slot(at,s,at,x.lease);if(slot<0){x.stage=0;++x.hold;continue;}
                x.slot=slot;x.stage=2;
                SendCommit(at,s,x.proposal);
                Log("ROLE_COMMIT",at,s,"slot="+std::to_string(slot));
                const int proposal=x.proposal;
                for(int attempt=1;attempt<=2;++attempt)
                    Simulator::Schedule(MilliSeconds(50*attempt),[this,at,s,proposal]() {
                        auto& q=r[at];if(q.role==1&&q.stage==2&&q.target==s&&
                            q.proposal==proposal&&Now()<q.lease) {
                            SendCommit(at,s,proposal);Log("ROLE_COMMIT_RETRY",at,s);
                        }
                    });
            } else if(p[0]=="C"&&p.size()==6) {
                int go=std::stoi(p[1]);int64_t slot=std::stoll(p[4]);
                if(x.role==0&&x.go==go&&x.stage==2&&x.proposal==std::stoi(p[3])&&
                   x.epoch==std::stoi(p[2])&&x.slot==slot&&Now()<x.lease) {
                    Send(at,go,"CA|"+std::to_string(at)+"|"+p[3]);
                    Log("ROLE_COMMIT_DUP",at,go);continue;
                }
                if(x.role!=0||x.go!=go||x.stage!=1||x.proposal!=std::stoi(p[3])||
                   x.epoch!=std::stoi(p[2])||slot<=Now()||std::stoll(p[5])<=slot+formationMs)continue;
                x.stage=2;x.slot=slot;
                if(dropCommitAckOnce&&!commitAckDropped) {
                    commitAckDropped=true;Log("ROLE_COMMIT_ACK_DROPPED",at,go);
                } else Send(at,go,"CA|"+std::to_string(at)+"|"+p[3]);
                Simulator::Schedule(MilliSeconds(slot-Now()),[this,at,go]() {Promote(at,go);});
            } else if(p[0]=="CA"&&p.size()==3) {
                if(x.role==1&&x.stage==2&&x.target==std::stoi(p[1])&&
                   x.proposal==std::stoi(p[2])){x.stage=3;Log("ROLE_COMMIT_ACK",at,x.target);}
            } else if(p[0]=="Q"&&p.size()==3) {
                int source=std::stoi(p[1]);
                if(x.role==1&&x.epoch==std::stoi(p[2]))
                    Simulator::Schedule(MilliSeconds(12+(at*7+source*11)%19),
                        [this,at,source,epoch=p[2]]() {
                            if(r[at].role==1&&r[at].epoch==std::stoi(epoch))
                                Send(at,source,"QA|"+std::to_string(at)+"|"+epoch);
                        });
            } else if(p[0]=="QA"&&p.size()==3) {
                int target=std::stoi(p[1]);
                if(x.role==1&&x.stage==3&&x.target==target&&
                   x.peer.neighbors.count(target)&&x.peer.neighbors[target].epoch==std::stoi(p[2])) {
                    Log("CONTROL_REACHABLE",at,target,"epoch="+p[2]);
                    x.controlVerified=true;x.stage=0;x.nextFollower=0;MoveNext(at,target);
                }
            } else if(p[0]=="A"&&(p.size()==7||(phaseC&&p.size()==9))) {
                int old=std::stoi(p[1]),client=std::stoi(p[2]);int64_t lease=std::stoll(p[4]);
                size_t reserved=0;
                for(const auto& [candidate,until]:x.admission)
                    if(candidate!=client&&until>Now()&&!x.roster.count(candidate))++reserved;
                reserved+=U2ReservedCount(at,client);
                if(x.role!=1||denyAdmission||client==denyAdmissionClient||
                    client<0||client>=n||
                    x.roster.size()+reserved>=static_cast<size_t>(x.capacity)||
                    lease<Now()+joinMs+500)continue;
                if(std::hypot(Pos(at).x-std::stod(p[5]),Pos(at).y-std::stod(p[6]))>
                   radioRangeM-2-forecastErrorM)continue;
                if(phaseC&&p.size()==9) {
                    const double secondsAhead=(joinMs+maxWaitMs+400)/1000.0;
                    const double futureX=std::stod(p[5])+std::stod(p[7])*secondsAhead;
                    const double futureY=std::stod(p[6])+std::stod(p[8])*secondsAhead;
                    const auto now=Pos(at);
                    if(std::hypot(futureX-now.x-x.velocityX*secondsAhead,
                                  futureY-now.y-x.velocityY*secondsAhead)>
                       radioRangeM-2-forecastErrorM) {
                        Log("ADMISSION_FORECAST_REJECT",at,client);continue;
                    }
                }
                x.admission[client]=lease;x.admissionSource[client]=old;
                x.admissionEpoch[client]=x.epoch;
                x.admissionProposal[client]=std::stoi(p[3]);
                const std::string token=p[1]+"-"+p[2]+"-"+p[3]+"-"+
                    std::to_string(x.epoch)+"-"+p[4];
                if(minimalIdleMove)x.admissionToken[client]=token;
                const std::string admissionAck="AA|"+std::to_string(at)+"|"+
                    p[2]+"|"+p[3]+"|"+std::to_string(x.epoch)+"|"+p[4]+
                    (minimalIdleMove?"|"+token:"");
                Simulator::Schedule(MilliSeconds(12+(at*7+old*11)%19),
                    [this,at,old,admissionAck]() {
                        if(r[at].role==1)Send(at,old,admissionAck);
                    });
                Log("ADMISSION_GRANT",at,client,
                    "token="+(minimalIdleMove?token:std::string("legacy"))+
                    ";lease="+p[4]+";capacity="+std::to_string(x.capacity));
                if(phaseC&&revokeTargetAfterAdmissionOnce&&!targetCapacityRevoked) {
                    targetCapacityRevoked=true;
                    // Revoke after the admission/slot exchange, so the fault
                    // exercises the pre-detach recheck rather than an early
                    // slot rejection caused by delayed control replies.
                    Simulator::Schedule(MilliSeconds(60),[this,at]() {
                        auto& q=r[at];q.capacity=static_cast<int>(q.roster.size());
                        Log("TARGET_CAPACITY_REVOKED",at,-1,
                            "capacity="+std::to_string(q.capacity));
                    });
                }
            } else if(p[0]=="AA"&&(p.size()==6||
                      (minimalIdleMove&&p.size()==7))) {
                int target=std::stoi(p[1]),client=std::stoi(p[2]),proposal=std::stoi(p[3]);
                if(x.role!=1||x.stage!=5||x.target!=target||x.proposal!=proposal||
                   !x.roster.count(client))continue;
                if(std::stoll(p[5])!=x.lease)continue;
                if(minimalIdleMove) {
                    const std::string expected=std::to_string(at)+"-"+p[2]+"-"+
                        p[3]+"-"+p[4]+"-"+p[5];
                    if(p.size()!=7||p[6]!=expected)continue;
                    x.moveReservationToken=p[6];
                }
                if(minimalIdleMove&&LocallyIdleForMove(at,client)) {
                    const auto peer=x.peer.neighbors.find(target);
                    const int64_t slot=Now()+std::max<int64_t>(5000,clockGuardMs+100);
                    if(peer==x.peer.neighbors.end()||Now()-peer->second.seen>1300||
                       peer->second.epoch!=std::stoi(p[4])||
                       slot+joinMs+clockGuardMs>=x.lease) {
                        x.stage=0;++x.hold;
                        Log("MINIMAL_IDLE_HOLD",at,client,"target_or_lease_changed");
                        continue;
                    }
                    x.slot=x.slotEarliest=x.slotLatest=slot;
                    x.stage=6;++permits;
                    Send(at,client,"M|"+std::to_string(at)+"|"+
                        std::to_string(target)+"|"+std::to_string(x.epoch)+"|"+
                        p[4]+"|"+p[3]+"|"+std::to_string(slot)+"|"+p[5]);
                    Log("MINIMAL_IDLE_PERMIT",at,client,
                        "target="+std::to_string(target)+";slot="+
                        std::to_string(slot)+";reservation="+
                        x.moveReservationToken+";unacked_bytes="+
                        std::to_string(UnackedBytesForMove(at,client)));
                    ArmMinimalIdleGuard(at,client,target,proposal,slot);
                    continue;
                }
                int64_t slot=Slot(at,client,target,std::stoll(p[5]));
                if(slot<0){x.stage=0;++x.hold;continue;}
                x.slot=slot;
                if(phaseC) {
                    x.stage=10;
                    Send(at,target,"SC|"+std::to_string(at)+"|"+p[2]+"|"+p[3]+"|"+
                        p[4]+"|"+std::to_string(x.slotEarliest)+"|"+
                        std::to_string(slot)+"|"+std::to_string(x.slotLatest)+"|"+p[5]);
                    const int retryProposal=x.proposal,client=std::stoi(p[2]);
                    const int targetEpoch=std::stoi(p[4]);
                    for(int attempt=1;attempt<=2;++attempt)
                        Simulator::Schedule(MilliSeconds(75*attempt),
                            [this,at,target,client,retryProposal,targetEpoch]() {
                                const auto& q=r[at];
                                if(q.role!=1||q.stage!=10||q.target!=target||
                                   q.proposal!=retryProposal||q.slot<=Now()+100||
                                   !q.roster.count(client)||
                                   !q.peer.neighbors.count(target)||
                                   q.peer.neighbors.at(target).epoch!=targetEpoch)return;
                                Send(at,target,"SC|"+std::to_string(at)+"|"+
                                    std::to_string(client)+"|"+
                                    std::to_string(retryProposal)+"|"+
                                    std::to_string(targetEpoch)+"|"+
                                    std::to_string(q.slotEarliest)+"|"+
                                    std::to_string(q.slot)+"|"+
                                    std::to_string(q.slotLatest)+"|"+
                                    std::to_string(q.lease));
                                Log("SLOT_PROPOSE_RETRY",at,target,
                                    "client="+std::to_string(client));
                            });
                    Log("SLOT_PROPOSE",at,target,"client="+p[2]+";window=["+
                        std::to_string(x.slotEarliest)+","+
                        std::to_string(x.slotLatest)+"];slot="+
                        std::to_string(slot)+";lease="+p[5]);
                    const int holdProposal=retryProposal;
                    Simulator::Schedule(MilliSeconds(threePiDirect?
                        2*sdOneWayMs+2000:600),[this,at,holdProposal]() {
                        auto& q=r[at];if(q.stage==10&&q.proposal==holdProposal) {
                            q.stage=0;++q.hold;Log("SLOT_ACK_TIMEOUT_HOLD",at,q.target);
                        }
                    });
                    continue;
                }
                x.stage=6;++permits;
                Send(at,client,"M|"+std::to_string(at)+"|"+std::to_string(target)+"|"+
                    std::to_string(x.epoch)+"|"+p[4]+"|"+p[3]+"|"+
                    std::to_string(slot)+"|"+p[5]);
                Log("MOVE_PERMIT",at,client,"slot="+std::to_string(slot));
            } else if(phaseC&&p[0]=="SC"&&p.size()==9) {
                const int old=std::stoi(p[1]),client=std::stoi(p[2]);
                const int proposal=std::stoi(p[3]),epoch=std::stoi(p[4]);
                const int64_t earliest=std::stoll(p[5]),slot=std::stoll(p[6]),
                    latest=std::stoll(p[7]),lease=std::stoll(p[8]);
                size_t reserved=0;
                for(const auto& [candidate,until]:x.admission)
                    if(candidate!=client&&until>Now()&&!x.roster.count(candidate))++reserved;
                reserved+=U2ReservedCount(at,client);
                if(x.role!=1||x.epoch!=epoch||client<0||client>=n||
                   !x.admission.count(client)||x.admission[client]!=lease||
                   !x.admissionEpoch.count(client)||x.admissionEpoch[client]!=x.epoch||
                   x.admissionSource[client]!=old||x.admissionProposal[client]!=proposal||
                   x.roster.size()+reserved>=static_cast<size_t>(x.capacity)||
                   earliest>slot||slot>latest||slot<=Now()+80||
                   latest+joinMs+clockGuardMs>=lease) {
                    Log("SLOT_REJECT",at,old,"client="+p[2]);continue;
                }
                const std::string slotAck="SCA|"+std::to_string(at)+"|"+
                    p[2]+"|"+p[3]+"|"+p[4]+"|"+p[5]+"|"+p[6]+"|"+
                    p[7]+"|"+p[8];
                Simulator::Schedule(MilliSeconds(12+(at*7+old*11)%19),
                    [this,at,old,slotAck]() {
                        if(r[at].role==1)Send(at,old,slotAck);
                    });
                Log("SLOT_ACCEPT",at,old,"client="+p[2]+";window=["+
                    p[5]+","+p[7]+"];slot="+p[6]);
            } else if(phaseC&&p[0]=="SCA"&&p.size()==9) {
                const int target=std::stoi(p[1]),client=std::stoi(p[2]);
                const int64_t slot=std::stoll(p[6]),lease=std::stoll(p[8]);
                if(x.role!=1||x.stage!=10||x.target!=target||
                   x.proposal!=std::stoi(p[3])||x.slot!=slot||x.lease!=lease||
                   x.slotEarliest!=std::stoll(p[5])||
                   x.slotLatest!=std::stoll(p[7])||
                   slot<=Now()+80||!x.roster.count(client)||
                   !x.peer.neighbors.count(target)||
                   Now()-x.peer.neighbors[target].seen>1300||
                   x.peer.neighbors[target].epoch!=std::stoi(p[4]))continue;
                x.stage=6;++permits;
                Send(at,client,"M|"+std::to_string(at)+"|"+std::to_string(target)+"|"+
                    std::to_string(x.epoch)+"|"+p[4]+"|"+p[3]+"|"+
                    p[6]+"|"+p[8]);
                Log("SLOT_AGREED",at,target,"client="+p[2]+";window=["+
                    p[5]+","+p[7]+"];slot="+p[6]);
                Log("MOVE_PERMIT",at,client,"slot="+p[6]);
                ArmMoveGuard(at,client,target,x.proposal,slot);
            } else if(phaseC&&p[0]=="SX"&&p.size()==4) {
                const int old=std::stoi(p[1]),client=std::stoi(p[2]);
                if(x.role==1&&x.admissionSource.count(client)&&
                   x.admissionSource[client]==old&&
                   x.admissionProposal[client]==std::stoi(p[3])&&
                   !x.roster.count(client)) {
                    x.admission.erase(client);x.admissionSource.erase(client);
                    x.admissionEpoch.erase(client);
                    x.admissionProposal.erase(client);
                    x.admissionToken.erase(client);
                    Log("SLOT_RESERVATION_RELEASED",at,client);
                }
            } else if(phaseC&&p[0]=="MX"&&p.size()==4) {
                const int old=std::stoi(p[1]);
                if(x.role==0&&x.go==old&&x.stage==6&&
                   x.proposal==std::stoi(p[2])&&x.slot==std::stoll(p[3])&&
                   Now()<x.slot) {
                    x.stage=0;x.target=-1;x.dataPauseAt=-1;x.dataPauseUntil=-1;
                    Log("MOVE_CANCELLED_BEFORE_DETACH",at,old);
                }
            } else if(p[0]=="M"&&p.size()==8) {
                int old=std::stoi(p[1]),target=std::stoi(p[2]);int64_t slot=std::stoll(p[6]);
                if(x.role!=0||x.stage!=0||x.go!=old||x.epoch!=std::stoi(p[3])||
                   (phaseC&&slot+joinMs+clockGuardMs>=std::stoll(p[7]))||
                   (!phaseB&&(!x.peer.neighbors.count(target)||
                    Now()-x.peer.neighbors[target].seen>1500||
                    x.peer.neighbors[target].epoch!=std::stoi(p[4])))||slot<=Now())continue;
                x.target=target;x.moveSource=old;x.proposal=std::stoi(p[5]);x.lease=std::stoll(p[7]);
                x.moveSourceEpoch=x.epoch;
                x.moveTargetEpoch=std::stoi(p[4]);
                x.activeMoveEpoch=++x.moveEpochCounter;
                Log("MOVE_EPOCH_BEGIN",at,target,"move_epoch="+
                    std::to_string(x.activeMoveEpoch)+";proposal="+p[5]);
                x.stage=6;x.slot=slot;
                if(phaseC){x.dataPauseAt=std::max<int64_t>(Now(),slot-100);
                    x.dataPauseUntil=x.lease;
                    Log("DATA_PAUSE_PLANNED",at,old,"at="+
                        std::to_string(x.dataPauseAt));}
                Simulator::Schedule(MilliSeconds(slot-Now()),[this,at,old,target]() {
                    auto& q=r[at];if(q.role!=0||q.go!=old||q.stage!=6||Now()>=q.lease)return;
                    Send(at,old,"L|"+std::to_string(at)+"|"+std::to_string(q.epoch)+"|"+
                        std::to_string(q.proposal)+"|"+std::to_string(q.activeMoveEpoch));
                    Log("LEAVE_REQUEST",at,old);
                });
                if(phaseC)Simulator::Schedule(MilliSeconds(slot-Now()+700),
                    [this,at,old,proposal=x.proposal]() {
                        auto& q=r[at];
                        if(q.role==0&&q.go==old&&q.stage==6&&q.proposal==proposal) {
                            q.stage=0;q.target=-1;q.dataPauseAt=-1;
                            q.dataPauseUntil=-1;++q.hold;
                            Log("LEAVE_ACK_TIMEOUT_HOLD",at,old);
                        }
                    });
            } else if(p[0]=="L"&&(p.size()==3||p.size()==5)) {
                int client=std::stoi(p[1]);if(x.role!=1||
                    x.epoch!=std::stoi(p[2]))continue;
                if(p.size()==5) {
                    if(!x.roster.count(client)||x.stage!=6||x.proposal!=std::stoi(p[3])||
                       std::stoi(p[4])<=x.clientMoveEpoch[client])continue;
                    if(minimalIdleMove) {
                        const auto peer=x.peer.neighbors.find(x.target);
                        const bool safe=LocallyIdleForMove(at,client)&&
                            peer!=x.peer.neighbors.end()&&
                            Now()-peer->second.seen<=1300&&
                            peer->second.capacity>
                                static_cast<int>(peer->second.roster.size())&&
                            x.moveReservationToken==std::to_string(at)+"-"+
                                std::to_string(client)+"-"+p[3]+"-"+
                                std::to_string(peer->second.epoch)+"-"+
                                std::to_string(x.lease)&&
                            Now()+joinMs+clockGuardMs<x.lease;
                        if(!safe) {
                            Send(at,client,"LX|"+std::to_string(at)+"|"+p[3]);
                            Send(at,x.target,"SX|"+std::to_string(at)+"|"+
                                std::to_string(client)+"|"+p[3]);
                            x.stage=0;++x.hold;
                            Log("LEAVE_REJECT_HOLD",at,client,
                                "final_guard;unacked_bytes="+
                                std::to_string(UnackedBytesForMove(at,client)));
                            continue;
                        }
                    }
                    x.clientMoveEpoch[client]=std::stoi(p[4]);
                } else if(x.stage!=3||x.target!=client)continue;
                x.roster.erase(client);
                Send(at,client,"LA|"+std::to_string(at)+"|"+p[2]+
                    (p.size()==5?"|"+p[3]+"|"+p[4]:""));
            } else if(p[0]=="LX"&&p.size()==3) {
                const int old=std::stoi(p[1]);
                if(x.role==0&&x.go==old&&x.stage==6&&
                   x.proposal==std::stoi(p[2])) {
                    x.stage=0;x.target=-1;x.dataPauseAt=-1;
                    x.dataPauseUntil=-1;++x.hold;
                    Log("LEAVE_REJECTED_HOLD",at,old);
                }
            } else if(p[0]=="LA"&&(p.size()==3||p.size()==5)) {
                int old=std::stoi(p[1]);
                if(phaseC&&p.size()==3&&x.role==2&&x.stage==2&&
                   x.moveSource==old&&x.epoch==std::stoi(p[2])) {
                    x.stage=11;Log("PROMOTER_DETACH",at,old);
                    FinishPromoteFormation(at,old);continue;
                }
                if(x.role!=0||x.go!=old||x.stage!=6||
                    p.size()!=5||x.proposal!=std::stoi(p[3])||
                    x.activeMoveEpoch!=std::stoi(p[4]))continue;
                x.role=2;x.go=-1;x.outageStart=Now();Log("DETACH",at,old);
                Simulator::Schedule(MilliSeconds(SampleJoinMs()),[this,at,old]() {JoinTarget(at,old);});
            } else if(p[0]=="J"&&(p.size()==3||p.size()==5)) {
                int client=std::stoi(p[1]);if(x.role!=1||client<0||client>=n||
                    x.epoch!=std::stoi(p[2])||
                    (!x.roster.count(client)&&x.roster.size()+U2ReservedCount(at,client)>=
                        static_cast<size_t>(x.capacity))||
                    !x.admission.count(client)||x.admission[client]<=Now())continue;
                if(phaseC&&x.admissionEpoch[client]!=x.epoch)continue;
                if(p.size()==5) {
                    if(!x.admissionProposal.count(client)||
                       x.admissionProposal[client]!=std::stoi(p[3])||
                       std::stoi(p[4])<=0)continue;
                    x.clientMoveEpoch[client]=std::stoi(p[4]);
                } else if(x.admissionProposal.count(client))continue;
                if(client==failJoinClient) {
                    Log("TARGET_JOIN_FAILED",at,client,"injected");continue;
                }
                x.roster.insert(client);
                if(client==failIpClient) {
                    Log("TARGET_IP_FAILED",at,client,"association_without_ip_ready");
                    continue;
                }
                if(dropJoinAckOnce&&!joinAckDropped) {
                    joinAckDropped=true;Log("JOIN_ACK_DROPPED",at,client);
                } else Send(at,client,"JA|"+std::to_string(at)+"|"+p[2]+
                    (p.size()==5?"|"+p[3]+"|"+p[4]:""));
            } else if(p[0]=="JX"&&p.size()==4) {
                const int client=std::stoi(p[1]);
                if(x.role!=1||client<0||client>=n||
                   !x.admissionProposal.count(client)||
                   x.admissionProposal[client]!=std::stoi(p[2])||
                   x.clientMoveEpoch[client]!=std::stoi(p[3]))continue;
                x.roster.erase(client);
                x.admission.erase(client);
                x.admissionEpoch.erase(client);
                x.admissionSource.erase(client);
                x.admissionProposal.erase(client);
                x.admissionToken.erase(client);
                Log("TARGET_JOIN_ABORTED",at,client,"proposal="+p[2]);
            } else if(p[0]=="RB"&&p.size()==7) {
                const int client=std::stoi(p[1]),epoch=std::stoi(p[2]);
                const int64_t until=std::stoll(p[4]);const int target=std::stoi(p[5]);
                if(x.role!=1||client<0||client>=n||x.epoch!=epoch||
                   target<0||target>=n||until<=Now()+200||
                   x.clientMoveEpoch[client]!=std::stoi(p[6])||
                   x.roster.size()+U2ReservedCount(at,client)>=
                       static_cast<size_t>(x.capacity))continue;
                x.rollbackPending[client]={target,std::stoi(p[3]),std::stoi(p[6]),until};
                Send(at,target,"RQS|"+std::to_string(at)+"|"+p[1]+"|"+
                    p[3]+"|"+p[4]+"|"+p[6]);
                Log("ROSTER_QUERY_SENT",at,target,"client="+p[1]);
            } else if(p[0]=="RQS"&&p.size()==6) {
                const int old=std::stoi(p[1]),client=std::stoi(p[2]);
                if(x.role!=1||old<0||old>=n||client<0||client>=n)continue;
                // A JOIN may still be queued in the radio after the old GO's
                // roster query. Revoke the matching unused reservation before
                // answering "absent", so that late JOIN cannot create two owners.
                if(!x.roster.count(client)&&x.admissionSource.count(client)&&
                   x.admissionSource[client]==old&&
                   x.admissionProposal.count(client)&&
                   x.admissionProposal[client]==std::stoi(p[3])) {
                    x.admission.erase(client);
                    x.admissionEpoch.erase(client);
                    x.admissionSource.erase(client);
                    x.admissionProposal.erase(client);
                    Log("ROLLBACK_RESERVATION_CANCELLED",at,client,
                        "proposal="+p[3]);
                }
                Send(at,old,"RQR|"+std::to_string(at)+"|"+p[2]+"|"+
                    p[3]+"|"+(x.roster.count(client)?"1":"0")+"|"+p[4]+"|"+p[5]);
            } else if(p[0]=="RQR"&&p.size()==7) {
                const int target=std::stoi(p[1]),client=std::stoi(p[2]);
                if(x.role!=1||client<0||client>=n||!x.rollbackPending.count(client))continue;
                const auto pending=x.rollbackPending.at(client);
                if(pending.target!=target||pending.proposal!=std::stoi(p[3])||
                   pending.lease!=std::stoll(p[5])||
                   pending.moveEpoch!=std::stoi(p[6])||Now()>=pending.lease)continue;
                if(p[4]=="1") {
                    Send(at,client,"RBN|"+std::to_string(at)+"|"+p[3]+"|"+p[6]);
                    Log("ROLLBACK_DENIED_TARGET_MEMBER",at,client);continue;
                }
                x.admission[client]=pending.lease;
                x.admissionEpoch[client]=x.epoch;
                x.admissionSource[client]=at;
                x.admissionProposal[client]=pending.proposal;
                Send(at,client,"RBA|"+std::to_string(at)+"|"+
                    std::to_string(x.epoch)+"|"+p[3]+"|"+p[6]);
                Log("ROSTER_RECONCILED",at,target,"client="+p[2]+";present=0");
                Log("ROLLBACK_ADMISSION",at,client);
                if(x.stage==6&&x.proposal==pending.proposal) {
                    x.stage=0;x.failedUntil[client]=Now()+30000;++x.hold;
                    if(phaseC)x.readyAt=Now()+dwellMs;
                    Log("MOVE_FAILED_HOLD",at,client,"proposal="+p[3]);
                    if(enableReplace&&at%5==0&&!x.verified.empty())
                        Log("MERGE_PARTIAL_HOLD",at,target,"client="+p[2]);
                }
            } else if(p[0]=="RBN"&&p.size()==4) {
                const int old=std::stoi(p[1]);
                if(x.role!=2||x.stage!=7||x.target!=old||
                   x.proposal!=std::stoi(p[2])||
                   x.activeMoveEpoch!=std::stoi(p[3]))continue;
                x.stage=6;x.target=x.rollbackTarget;x.epoch=x.moveTargetEpoch;
                Send(at,x.target,"J|"+std::to_string(at)+"|"+
                    std::to_string(x.epoch)+"|"+std::to_string(x.proposal)+"|"+
                    std::to_string(x.activeMoveEpoch));
                Log("TARGET_MEMBER_RECOVERY",at,x.target);
                Simulator::Schedule(MilliSeconds(800),[this,at,old]() {
                    auto& q=r[at];if(q.role==2&&q.stage==6)
                        BeginRollback(at,old,"target_ack_retry_timeout");
                });
            } else if(p[0]=="RBA"&&p.size()==5) {
                const int old=std::stoi(p[1]);
                if(x.role!=2||x.stage!=7||x.target!=old||
                   x.epoch!=std::stoi(p[2])||x.proposal!=std::stoi(p[3])||
                   x.activeMoveEpoch!=std::stoi(p[4]))continue;
                x.stage=8;
                Send(at,old,"RBC|"+std::to_string(at)+"|"+p[2]+"|"+p[3]+"|"+p[4]);
            } else if(p[0]=="RBC"&&p.size()==5) {
                const int client=std::stoi(p[1]);
                if(x.role!=1||client<0||client>=n||x.epoch!=std::stoi(p[2])||
                   !x.admission.count(client)||x.admission[client]<=Now()||
                   x.admissionProposal[client]!=std::stoi(p[3])||
                   x.clientMoveEpoch[client]!=std::stoi(p[4])||
                   (!x.roster.count(client)&&
                    x.roster.size()+U2ReservedCount(at,client)>=
                        static_cast<size_t>(x.capacity)))continue;
                x.roster.insert(client);
                Send(at,client,"RBD|"+std::to_string(at)+"|"+p[2]+"|"+p[3]+"|"+p[4]);
                const int64_t until=x.admission[client];
                Simulator::Schedule(MilliSeconds(until-Now()),[this,at,client,until]() {
                    auto& q=r[at];
                    if(q.admission.count(client)&&q.admission[client]==until) {
                        q.roster.erase(client);q.admission.erase(client);
                        q.admissionEpoch.erase(client);
                        Log("ROLLBACK_LEASE_EXPIRED",at,client);
                    }
                });
            } else if(p[0]=="RBD"&&p.size()==5) {
                const int old=std::stoi(p[1]);
                if(x.role!=2||x.stage!=8||x.target!=old||
                   x.epoch!=std::stoi(p[2])||x.proposal!=std::stoi(p[3])||
                   x.activeMoveEpoch!=std::stoi(p[4]))continue;
                x.stage=9;
                Send(at,old,"PING|"+std::to_string(at)+"|"+p[2]+"|"+p[3]+"|"+p[4],true);
            } else if(p[0]=="RBV"&&p.size()==4) {
                const int client=std::stoi(p[1]);
                if(x.role==1&&x.roster.count(client)&&
                   x.clientMoveEpoch[client]==std::stoi(p[3])) {
                    x.admission.erase(client);x.admissionSource.erase(client);
                    x.admissionEpoch.erase(client);
                    x.rollbackPending.erase(client);
                    Log("ROLLBACK_ROSTER_CONFIRMED",at,client);
                    if(u4Execute&&x.u4Move.active&&
                       x.u4Move.mover==client&&
                       x.u4Move.txn==std::stoi(p[2])) {
                        Log("U4_ROLLBACK_COMPLETE",at,client,
                            "txn="+p[2]);
                        x.u4Move={};x.stage=0;
                        if(x.u2Offer.active&&
                           x.u2Offer.transactionId==std::stoi(p[2]))
                            ReleaseU2Offer(at,"u4_rollback_complete");
                    }
                }
            } else if(p[0]=="JA"&&(p.size()==3||p.size()==5)) {
                int target=std::stoi(p[1]);if(x.role!=2||x.target!=target||
                    x.epoch!=std::stoi(p[2]))continue;
                if(x.stage==6&&(p.size()!=5||x.proposal!=std::stoi(p[3])||
                    x.activeMoveEpoch!=std::stoi(p[4])))continue;
                Send(at,target,"PING|"+std::to_string(at)+"|"+p[2]+
                    (p.size()==5?"|"+p[3]+"|"+p[4]:""),true);
            } else if(p[0]=="V"&&p.size()==4) {
                int client=std::stoi(p[1]);
                if(x.role!=1||!x.roster.count(client)||!x.admissionSource.count(client)||
                   x.admissionProposal[client]!=std::stoi(p[2])||
                   x.clientMoveEpoch[client]!=std::stoi(p[3]))continue;
                Send(at,x.admissionSource[client],"VF|"+p[1]+"|"+p[2]+"|"+
                    p[3]);
                U6OnVerifiedArrival(at,client,std::stoi(p[2]));
            } else if(p[0]=="VF"&&p.size()==4) {
                int client=std::stoi(p[1]);if(x.role!=1||x.stage!=6||
                    x.proposal!=std::stoi(p[2])||
                    x.clientMoveEpoch[client]!=std::stoi(p[3]))continue;
                x.verified[client]=x.proposal;x.stage=0;++verified;
                x.rollbackPending.erase(client);
                Log("MOVE_APP_VERIFIED",at,client);
                U6OnOldVerified(at,client,std::stoi(p[2]));
                if(u4Execute&&x.u4Move.active&&
                   x.u4Move.mover==client&&
                   x.u4Move.txn==x.proposal) {
                    Log("U4_APP_VERIFIED",at,client,
                        "case="+std::to_string(x.u4Move.caseId)+
                        ";demand="+std::to_string(x.u4Move.demandId)+
                        ";txn="+std::to_string(x.u4Move.txn));
                    x.u4Move={};
                    if(x.u2Offer.active&&
                       x.u2Offer.transactionId==x.proposal)
                        ReleaseU2Offer(at,"u4_app_verified");
                }
                if(x.target>=0&&x.target<n&&x.peer.neighbors.count(x.target)&&
                   Now()-x.peer.neighbors[x.target].seen<1300)
                    Simulator::Schedule(MilliSeconds(100),[this,at,target=x.target]() {
                        MoveNext(at,target);
                    });
            } else if(p[0]=="MF"&&p.size()==4) {
                const int client=std::stoi(p[1]),proposal=std::stoi(p[2]);
                if(x.role==1&&x.stage==6&&x.proposal==proposal&&
                   client>=0&&client<n&&x.clientMoveEpoch[client]==std::stoi(p[3]))
                    Log("MOVE_FAILURE_REPORTED",at,client,"proposal="+p[2]);
            } else if(p[0]=="GJ"&&p.size()==4) {
                int go=std::stoi(p[1]);int64_t lease=std::stoll(p[3]);
                size_t reserved=0;
                for(const auto& [candidate,until]:x.admission)
                    if(candidate!=go&&until>Now()&&!x.roster.count(candidate))++reserved;
                reserved+=U2ReservedCount(at,go);
                if(go<0||go>=n||x.role!=1||x.epoch!=std::stoi(p[2])||
                   lease<=Now()+joinMs+300||
                   x.roster.size()+reserved>=static_cast<size_t>(x.capacity))continue;
                x.admission[go]=lease;x.admissionEpoch[go]=x.epoch;
                const std::string joinAck="GJA|"+std::to_string(at)+"|"+
                    p[2]+"|"+p[3];
                Simulator::Schedule(MilliSeconds(12+(at*7+go*11)%19),
                    [this,at,go,joinAck]() {
                        if(r[at].role==1)Send(at,go,joinAck);
                    });
            } else if(p[0]=="GJA"&&p.size()==4) {
                int target=std::stoi(p[1]);
                if(x.role!=1||x.stage!=8||x.target!=target||
                   x.roster.size()!=1||x.lease!=std::stoll(p[3]))continue;
                x.goUptime+=Now()-x.roleSince;
                x.role=2;x.roster.clear();x.go=-1;x.epoch=std::stoi(p[2]);
                x.outageStart=Now();x.moveSource=-1;
                Log("GO_DETACH",at,target);
                const int sampledJoin=SampleJoinMs();
                Simulator::Schedule(MilliSeconds(sampledJoin),[this,at,target]() {
                    auto& q=r[at];if(q.role!=2||q.stage!=8||Now()>=q.lease)return;
                    Send(at,target,"J|"+std::to_string(at)+"|"+
                        std::to_string(q.epoch));
                });
                if(phaseC) {
                    for(int attempt=1;attempt<=3;++attempt)
                        Simulator::Schedule(MilliSeconds(sampledJoin+250*attempt),
                            [this,at,target]() {
                                auto& q=r[at];
                                if(q.role==2&&q.stage==8&&Now()<q.lease) {
                                    Send(at,target,"J|"+std::to_string(at)+"|"+
                                        std::to_string(q.epoch));
                                    Log("GO_JOIN_RETRY",at,target);
                                }
                            });
                    const int64_t lease=x.lease;
                    Simulator::Schedule(MilliSeconds(lease-Now()+1),
                        [this,at,target,lease]() {
                            auto& q=r[at];
                            if(q.role==2&&q.stage==8&&q.lease==lease) {
                                q.role=3;q.stage=0;
                                Log("GO_JOIN_FAILED_PARTITIONED",at,target);
                            }
                        });
                }
            }
        }
    }
