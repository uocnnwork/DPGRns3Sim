// Internal component of the single integrated Engine.
    bool DataLinkAllowed(int a,int b,const std::string& wire)const {
        if(a<0||b<0||a>=n||b>=n||a==b)return false;
        const auto& source=r[a];const auto& target=r[b];
        // The Pi-only profile uses GO-to-GO SD for control; it never gives
        // the two groups an IP data link, even when both radios are in range.
        if(source.role==1&&target.role==1)return !threePiDirect;
        if(source.role==1&&target.role==0)
            return target.go==a&&source.roster.count(b)>0;
        if(source.role==0&&target.role==1)
            return source.go==b&&target.roster.count(a)>0;
        // After the target GO has accepted JOIN, the client is still role 2
        // until the application PING/PONG confirms the new data link.
        const bool verify=wire.rfind("PING|",0)==0||wire.rfind("PONG|",0)==0;
        if(!verify)return false;
        if(source.role==2&&target.role==1)
            return source.target==b&&(source.stage==6||source.stage==8||source.stage==9)&&
                   (target.roster.count(a)>0||
                    (verify&&target.recoveryPending.count(a)>0&&
                     target.recoveryPending.at(a)>=Now()));
        if(source.role==1&&target.role==2)
            return target.target==a&&(target.stage==6||target.stage==8||target.stage==9)&&
                   source.roster.count(b)>0;
        return false;
    }
    void Send(int a,int b,const std::string& wire,bool data=false,int bytes=0,
              bool sdServiceComplete=false) {
        if(a<0||b<0||a>=n||b>=n||a==b)return;
        if(u1Snapshot&&wire.rfind("GS|",0)==0&&
           (r[a].role!=1||r[b].role!=1)) {
            PacketLog("DROP",false,a,b,wire,0,"snapshot_role_changed");return;
        }
        if(dropSnapshotPartOnce&&!snapshotPartDropped&&wire.rfind("GS|",0)==0) {
            const auto fields=Split(wire);
            if(fields.size()==15&&fields[12]!="0") {
                snapshotPartDropped=true;
                PacketLog("DROP",false,a,b,wire,0,"snapshot_fragment_injected");
                return;
            }
        }
        if(dropAppVerify&&data&&
           (wire.rfind("PING|",0)==0||wire.rfind("PONG|",0)==0)) {
            PacketLog("DROP",true,a,b,wire,0,"app_verify_injected");return;
        }
        if(u5Relay&&data&&dropU5CustodyFragmentOnce&&
           !u5CustodyFragmentDropped&&wire.rfind("C5F|",0)==0) {
            u5CustodyFragmentDropped=true;
            PacketLog("DROP",true,a,b,wire,0,"u5_custody_fragment_injected");return;
        }
        if(u5Relay&&data&&dropU5CustodyAckOnce&&
           !u5CustodyAckDropped&&wire.rfind("C5A|",0)==0) {
            u5CustodyAckDropped=true;
            PacketLog("DROP",true,a,b,wire,0,"u5_custody_ack_injected");return;
        }
        if(u3Transfer&&!data&&wire.rfind("TRANSFER_RESPONSE|",0)==0&&
           dropU3ResponseOnce&&!u3ResponseDropped&&!sdServiceComplete) {
            u3ResponseDropped=true;
            PacketLog("DROP",false,a,b,wire,0,"u3_response_injected");return;
        }
        if(threePiDirect&&!data&&r[a].role==1&&r[b].role==1&&
           !sdServiceComplete) {
            const bool direct=std::hypot(Pos(a).x-Pos(b).x,
                                          Pos(a).y-Pos(b).y)<=radioRangeM;
            if(!direct||r[a].radioDown||r[b].radioDown) {
                PacketLog("DROP",false,a,b,wire,0,"sd_direct_link_unavailable");return;
            }
            const bool success=static_cast<int>(calibrationRng()%100)<sdEffectiveSuccessPct;
            if(!success) {
                PacketLog("DROP",false,a,b,wire,0,"sd_service_timeout");return;
            }
            PacketLog("SD_SCHEDULED",false,a,b,wire,0,"empirical_application_delay");
            Simulator::Schedule(MilliSeconds(sdOneWayMs),
                [this,a,b,wire,bytes]() {Send(a,b,wire,false,bytes,true);});
            return;
        }
        if(threePiDirect&&!data&&sdServiceComplete&&
           r[a].role==1&&r[b].role==1) {
            // Direct Wi-Fi Direct Service Discovery is an application-level
            // GO-to-GO exchange. It must not depend on a GO-mesh relay cache
            // or CF flooding eligibility after the sampled SD service delay.
            const bool direct=std::hypot(Pos(a).x-Pos(b).x,
                                          Pos(a).y-Pos(b).y)<=radioRangeM;
            if(!direct||r[a].radioDown||r[b].radioDown) {
                PacketLog("DROP",false,a,b,wire,0,"sd_direct_link_unavailable");return;
            }
            auto packet=Create<Packet>(reinterpret_cast<const uint8_t*>(wire.data()),
                                       wire.size());
            r[a].control->SendTo(packet,0,InetSocketAddress(ip[b],4404));
            PacketLog("TX",false,a,b,wire,0,"sd_direct_service",wire.size());
            if(u1Snapshot&&wire.rfind("GS|",0)==0) {
                const auto key=PacketKey(false,a,b,wire);
                ++pendingUnicast[key];
                Simulator::Schedule(MilliSeconds(80),[this,key,a,b,wire]() {
                    auto it=pendingUnicast.find(key);
                    if(it==pendingUnicast.end()||it->second<=0)return;
                    if(--it->second==0)pendingUnicast.erase(it);
                    PacketLog("DROP",false,a,b,wire,0,"sd_no_rx_timeout");
                });
            }
            ++controlTx;controlBytes+=wire.size();
            return;
        }
        if(!data&&!reorderApplied&&!reorderControlType.empty()&&
           wire.rfind(reorderControlType+"|",0)==0) {
            reorderApplied=true;
            Log("CONTROL_REORDER_DELAYED",a,b,
                "type="+reorderControlType+";delay_ms="+
                    std::to_string(reorderControlDelayMs));
            Simulator::Schedule(MilliSeconds(std::max(1,reorderControlDelayMs)),
                [this,a,b,wire,bytes,sdServiceComplete]() {
                    Send(a,b,wire,false,bytes,sdServiceComplete);
                });
            return;
        }
        if(phaseB&&r[a].radioDown){PacketLog("DROP",data,a,b,wire,0,"radio_down");return;}
        if(phaseB&&data&&!DataLinkAllowed(a,b,wire)) {
            PacketLog("DROP",true,a,b,wire,0,"wfd_data_link_matrix");return;
        }
        if(phaseB) {
            const auto& source=r[a];
            const bool allowed=source.role==1?
                (source.roster.count(b)>0||source.peer.neighbors.count(b)>0||
                 (wire.rfind("SJA|",0)==0&&
                  source.recoveryPending.count(b)>0&&
                  source.recoveryPending.at(b)>=Now())||
                 (source.stage==3&&source.target==b)||
                 (source.stage==6&&source.clientMoveEpoch.count(b)>0&&Now()<source.lease)||
                 source.rollbackPending.count(b)>0):
                source.role==0?(b==source.go):
                source.role==3?(b==source.recoveryTarget):
                (b==source.go||b==source.target||b==source.rollbackTarget||
                 b==source.moveSource);
            if(!allowed) {
                PacketLog("DROP",data,a,b,wire,0,"role_matrix");return;
            }
        }
        if(phaseB&&!data&&r[a].role==1&&!r[a].roster.count(b)&&
           r[a].peer.neighbors.count(b)&&Now()-r[a].peer.neighbors[b].seen<2000) {
            const auto& target=r[a].peer.neighbors[b];
            if(target.via>=0&&!relayControl) {
                PacketLog("DROP",false,a,b,wire,0,"relay_disabled");return;
            }
            if(!FloodAllowed(a)) {
                PacketLog("DROP",false,a,b,wire,0,"flood_rate_limit");return;
            }
            const int msg=static_cast<int>(++r[a].controlSeq);
            std::string envelope="CF|"+std::to_string(a)+"|"+std::to_string(b)+"|"+
                std::to_string(msg)+"|"+std::to_string(relayControl?relayHopLimit:1)+"|"+
                std::to_string(r[a].epoch)+"|"+std::to_string(target.epoch)+"|"+wire;
            r[a].seenControl[a*1000000+msg]=Now();
            Broadcast(a,envelope);
            return;
        }
        if(!phaseB&&!data&&wire.rfind("R|",0)!=0) {
            auto route=r[a].peer.neighbors.find(b);
            if(route!=r[a].peer.neighbors.end()&&route->second.via>=0&&
               Now()-route->second.seen<1300) {
                const int via=route->second.via;
                if(via!=a&&via!=b&&r[a].peer.neighbors.count(via)&&
                   r[a].peer.neighbors[via].via==-1&&
                   Now()-r[a].peer.neighbors[via].seen<1300) {
                    Send(a,via,"R|"+std::to_string(b)+"|"+
                         std::to_string(a)+"|"+wire);
                    return;
                }
            }
        }
        std::string body=wire;
        if(data&&bytes>static_cast<int>(body.size()))body+='#'+std::string(bytes-body.size()-1,'x');
        auto p=Create<Packet>(reinterpret_cast<const uint8_t*>(body.data()),body.size());
        (data?r[a].data:r[a].control)->SendTo(p,0,InetSocketAddress(ip[b],data?5404:4404));
        PacketLog("TX",data,a,b,wire,0,"",static_cast<int>(body.size()));
        if(phaseB) {
            const bool far=std::hypot(Pos(a).x-Pos(b).x,Pos(a).y-Pos(b).y)>radioRangeM;
            const auto key=PacketKey(data,a,b,wire);
            ++pendingUnicast[key];
            Simulator::Schedule(MilliSeconds(80),[this,key,data,a,b,wire,far]() {
                auto it=pendingUnicast.find(key);
                if(it==pendingUnicast.end()||it->second<=0)return;
                if(--it->second==0)pendingUnicast.erase(it);
                PacketLog("DROP",data,a,b,wire,0,
                    far?"out_of_range":"no_rx_timeout");
            });
        }
        if(!data){++controlTx;controlBytes+=body.size();}
    }
    void Broadcast(int a,const std::string& wire) {
        if(phaseB&&r[a].radioDown){PacketLog("DROP",false,a,-1,wire,0,"radio_down");return;}
        r[a].control->SendTo(Create<Packet>(reinterpret_cast<const uint8_t*>(wire.data()),wire.size()),0,
            InetSocketAddress(Ipv4Address("10.94.255.255"),4404));
        PacketLog("TX",false,a,-1,wire);
        ++controlTx;controlBytes+=wire.size();
    }
