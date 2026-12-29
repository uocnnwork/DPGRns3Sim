// Internal component of the single integrated Engine.
    void DataTick(int i) {
        auto& x=r[i];
        x.nextDataTickAt=Now()+500;
        auto pending=x.ownedJobs;
        if(phaseB)std::stable_sort(pending.begin(),pending.end(),[this](int a,int b) {
            if(jobs[a].priority!=jobs[b].priority)return jobs[a].priority>jobs[b].priority;
            if(jobs[a].deadline!=jobs[b].deadline)return jobs[a].deadline<jobs[b].deadline;
            return a<b;
        });
        for(int id:pending) {
            auto& j=jobs[id];
            // The source has only a local custody delegation, not remote
            // knowledge of delivery. It waits for expiry/offline reconciliation.
            if(x.u5Delegated.count(id)&&Now()<j.deadline)continue;
            if(j.release>Now()||(!omitSourceImageAck&&j.acked)||
               (omitSourceImageAck&&x.lastJobAttempt.count(id)))continue;
            if(j.deadline<=Now()) {x.releasedIntent.erase(id);if(!j.expired){
                j.expired=true;++x.deficit;
                if(x.role==2||x.role==3||x.outageStart>=0)j.missCause=2;
                else {
                    const int sourceGo=x.role==1?i:x.go;
                    bool path=sourceGo>=0&&sourceGo<n&&r[sourceGo].role==1&&
                        (x.role==1||std::hypot(Pos(i).x-Pos(sourceGo).x,
                           Pos(i).y-Pos(sourceGo).y)<=radioRangeM);
                    if(path){
                        bool destination=r[sourceGo].roster.count(j.dst)&&
                            std::hypot(Pos(sourceGo).x-Pos(j.dst).x,
                                       Pos(sourceGo).y-Pos(j.dst).y)<=radioRangeM;
                        if(!phaseC)
                            for(const auto& [peer,b]:r[sourceGo].peer.neighbors)
                                if(Now()-b.seen<1300&&b.roster.count(j.dst)&&
                                   std::hypot(Pos(sourceGo).x-Pos(peer).x,
                                              Pos(sourceGo).y-Pos(peer).y)<=radioRangeM&&
                                   std::hypot(Pos(peer).x-Pos(j.dst).x,
                                              Pos(peer).y-Pos(j.dst).y)<=radioRangeM)
                                    destination=true;
                        path=destination;
                    }
                    j.missCause=path?1:3;
                }
            }continue;}
            if(phaseB) {
                if(!ablateDemand&&
                   (!x.lastDemandAt.count(id)||Now()-x.lastDemandAt[id]>=1000)) {
                    x.lastDemandAt[id]=Now();
                    const std::string digest="D2|"+std::to_string(id)+"|"+
                        std::to_string(i)+"|"+std::to_string(j.dst)+"|"+
                        std::to_string(j.bytes)+"|"+std::to_string(j.priority)+"|"+
                        std::to_string(j.deadline)+"|"+std::to_string(x.epoch)+"|"+
                        std::to_string(++x.demandSeq)+"|2000";
                    if(x.role==1)ReceiveDemand(i,Split(digest));
                    else if(x.role==0)Send(i,x.go,digest);
                }
                if(phaseC&&x.dataPauseAt>=0&&Now()>=x.dataPauseAt&&
                   Now()<x.dataPauseUntil)continue;
                const int sendGo=x.role==1?i:x.go;
                const int sendEpoch=x.epoch;
                if(omitSourceImageAck) {
                    if(x.role==1) {
                        if(!x.roster.count(j.dst))continue;
                    } else {
                        const auto parent=x.peer.neighbors.find(sendGo);
                        if(x.role!=0||parent==x.peer.neighbors.end()||
                           Now()-parent->second.seen>1300||parent->second.epoch!=sendEpoch||
                           !parent->second.roster.count(i)||
                           !parent->second.roster.count(j.dst))continue;
                    }
                    Log("IMAGE_SEND_ONCE",i,j.dst,"job="+std::to_string(id));
                }
                const int64_t serviceMs=threePiDirect?
                    static_cast<int64_t>(std::ceil(j.bytes*8.0/dataGoodputKbps))+2500:1200;
                if(x.lastJobAttempt.count(id)&&Now()-x.lastJobAttempt[id]<serviceMs)continue;
                x.lastJobAttempt[id]=Now();
                const int count=(j.bytes+999)/1000;
                for(int frag=0;frag<count;frag++) {
                    const int payload=std::min(1000,j.bytes-frag*1000);
                    if(!threePiDirect) {
                        if(x.role==1)RouteFragment(i,i,id,j.dst,j.bytes,frag,count);
                        else if(x.role==0)Send(i,x.go,"UP|"+std::to_string(i)+"|"+
                            std::to_string(id)+"|"+std::to_string(j.dst)+"|"+
                            std::to_string(j.bytes)+"|"+std::to_string(frag)+"|"+
                            std::to_string(count)+"|"+std::to_string(x.epoch),true,payload);
                        continue;
                    }
                    const int64_t offset=threePiDirect?
                        static_cast<int64_t>(std::ceil(frag*8000.0/dataGoodputKbps)):0;
                    Simulator::Schedule(MilliSeconds(offset),[this,i,id,frag,count,payload,sendGo,sendEpoch]() {
                        auto& q=r[i];const auto& job=jobs[id];
                        if(omitSourceImageAck) {
                            // Retire the source intent locally after its transmit window,
                            // without consulting the result recorded at the destination.
                            if(frag==count-1)q.releasedIntent.erase(id);
                            if(Now()>=job.deadline||q.radioDown||q.go!=sendGo||
                               q.epoch!=sendEpoch||q.u5Delegated.count(id))return;
                        } else if(job.acked||job.expired)return;
                        if(q.role==1)RouteFragment(i,i,id,job.dst,job.bytes,frag,count);
                        else if(q.role==0)Send(i,q.go,"UP|"+std::to_string(i)+"|"+
                            std::to_string(id)+"|"+std::to_string(job.dst)+"|"+
                            std::to_string(job.bytes)+"|"+std::to_string(frag)+"|"+
                            std::to_string(count)+"|"+std::to_string(q.epoch),true,payload);
                    });
                }
                continue;
            }
            if(x.role==1)RouteData(i,i,id,j.dst,j.bytes);
            else if(x.role==0)Send(i,x.go,"DATA|"+std::to_string(i)+"|"+
                std::to_string(id)+"|"+std::to_string(j.dst)+"|"+
                std::to_string(j.bytes),true,j.bytes);
        }
        if(Now()+500<seconds*1000)Simulator::Schedule(MilliSeconds(500),&Engine::DataTick,this,i);
    }
    void RouteData(int go,int src,int id,int dst,int bytes) {
        auto& x=r[go];if(x.role!=1||src<0||src>=n||dst<0||dst>=n||
            id<0||!x.roster.count(src))return;
        if(!x.roster.count(dst)) {
            for(const auto& [peer,b]:x.peer.neighbors)if(b.via==-1&&Now()-b.seen<1300&&
                b.roster.count(dst)) {
                Send(go,peer,"X|"+std::to_string(go)+"|"+
                    std::to_string(src)+"|"+std::to_string(id)+"|"+
                    std::to_string(dst)+"|"+std::to_string(bytes),true,bytes);
                return;
            }
            return;
        }
        if(dst==go)Deliver(go,src,id);
        else Send(go,dst,"F|"+std::to_string(go)+"|"+std::to_string(src)+"|"+
            std::to_string(id),true,bytes);
    }
    void Deliver(int dst,int src,int id) {
        if(id<0||id>=static_cast<int>(jobs.size())||jobs[id].dst!=dst)return;
        auto& j=jobs[id];
        if(omitSourceImageAck&&j.receivedAt>=0)return;
        if(j.receivedAt<0) {
            j.receivedAt=Now();j.delivered=Now()<=j.deadline;
            Log("DATA_DELIVERED",dst,src,"job="+std::to_string(id));
        }
        if(u6Arbiter&&r[dst].role==1)U6ImageDone(dst,id);
        if(omitSourceImageAck) {
            if(r[dst].role==1)MeshAck(dst,dst,src,id);
            else if(r[dst].role==0)Send(dst,r[dst].go,"AR2|"+
                std::to_string(src)+"|"+std::to_string(id)+"|"+
                std::to_string(r[dst].go),true);
        }
        else if(src==dst)Ack(src,id);
        else if(phaseB) {
            const int origin=r[dst].dataOrigin.count(id)?r[dst].dataOrigin[id]:r[dst].go;
            if(r[dst].role==1)MeshAck(dst,origin,src,id);
            else if(r[dst].role==0)Send(dst,r[dst].go,"AR2|"+
                std::to_string(src)+"|"+std::to_string(id)+"|"+
                std::to_string(origin),true);
        }
        else if(r[dst].role==1&&r[dst].roster.count(src))Send(dst,src,"ACK|"+std::to_string(id),true);
        else if(r[dst].role==1)ForwardAck(dst,src,id);
        else if(r[dst].role==0)Send(dst,r[dst].go,"AR|"+std::to_string(src)+"|"+
            std::to_string(id),true);
    }
    void ForwardAck(int go,int src,int id) {
        for(const auto& [peer,b]:r[go].peer.neighbors)if(b.via==-1&&Now()-b.seen<1300&&
            b.roster.count(src)) {
            Send(go,peer,"XR|"+std::to_string(src)+"|"+std::to_string(id),true);
            return;
        }
    }
    void Ack(int src,int id) {
        if(id<0||id>=static_cast<int>(jobs.size())||jobs[id].src!=src)return;
        auto& j=jobs[id];if(!j.acked){j.acked=true;j.ackedAt=Now();
            r[src].releasedIntent.erase(id);
            if(minimalIdleMove) {
                if(r[src].role==1)r[src].localTransfers.erase(id);
                else if(r[src].role==0)
                    Send(src,r[src].go,"DONE|"+std::to_string(id),true);
            }
            if(r[src].hold>0&&r[src].changes>0)r[src].rescueAck++;
            Log("APP_ACK",src,j.dst,"job="+std::to_string(id));}
    }
    void OnData(int at,Ptr<Socket> sock) {
        Address from;
        while(auto pkt=sock->RecvFrom(from)) {
            const auto wire=Body(pkt);auto p=Split(wire);if(p.empty())continue;
            int sender=-1;
            if(InetSocketAddress::IsMatchingType(from)) {
                const auto address=InetSocketAddress::ConvertFrom(from).GetIpv4();
                for(int k=0;k<n;k++)if(ip[k]==address){sender=k;break;}
            }
            if(phaseB&&!DataLinkAllowed(sender,at,wire)) {
                PacketLog("DROP",true,sender,at,wire,0,"wfd_data_link_matrix",
                          static_cast<int>(pkt->GetSize()));
                continue;
            }
            PacketLog("RX",true,sender,at,wire,0,"",static_cast<int>(pkt->GetSize()));
            MarkUnicastRx(true,sender,at,wire);
            if(phaseB&&r[at].radioDown){PacketLog("DROP",true,sender,at,wire,0,"radio_down");continue;}
            if(u5Relay&&HandleU5Data(at,sender,p))continue;
            if(phaseB&&OnMeshData(at,sender,p,wire))continue;
            if(p[0]=="DATA"&&p.size()==5)
                RouteData(at,std::stoi(p[1]),std::stoi(p[2]),std::stoi(p[3]),std::stoi(p[4]));
            else if(p[0]=="X"&&p.size()==6) {
                int srcGo=std::stoi(p[1]),src=std::stoi(p[2]),id=std::stoi(p[3]);
                int dst=std::stoi(p[4]),bytes=std::stoi(p[5]);
                if(r[at].role!=1||srcGo<0||srcGo>=n||
                   !r[at].peer.neighbors.count(srcGo)||
                   r[at].peer.neighbors[srcGo].via!=-1||
                   !r[at].roster.count(dst))continue;
                if(dst==at)Deliver(at,src,id);
                else Send(at,dst,"F|"+std::to_string(at)+"|"+
                    std::to_string(src)+"|"+std::to_string(id),true,bytes);
            }
            else if(p[0]=="F"&&p.size()==4) {
                int go=std::stoi(p[1]);if(r[at].role==0&&r[at].go==go)Deliver(at,std::stoi(p[2]),std::stoi(p[3]));
            } else if(p[0]=="AR"&&p.size()==3) {
                int src=std::stoi(p[1]);if(r[at].role==1&&r[at].roster.count(src)) {
                    if(src==at)Ack(src,std::stoi(p[2]));
                    else Send(at,src,"ACK|"+p[2],true);
                } else if(r[at].role==1)ForwardAck(at,src,std::stoi(p[2]));
            } else if(p[0]=="XR"&&p.size()==3) {
                int src=std::stoi(p[1]);if(r[at].role!=1||!r[at].roster.count(src))continue;
                if(src==at)Ack(src,std::stoi(p[2]));
                else Send(at,src,"ACK|"+p[2],true);
            } else if(p[0]=="ACK"&&p.size()==2)Ack(at,std::stoi(p[1]));
            else if(p[0]=="PING"&&(p.size()==3||p.size()==5)) {
                int client=std::stoi(p[1]);
                const bool recovery=p.size()==3&&
                    r[at].recoveryPending.count(client)>0&&
                    r[at].recoveryPending.at(client)>=Now();
                if(r[at].role==1&&
                    (r[at].roster.count(client)||recovery)&&
                    r[at].epoch==std::stoi(p[2])&&
                    (p.size()==3?!r[at].admissionProposal.count(client):
                     r[at].admissionProposal[client]==std::stoi(p[3])&&
                     r[at].clientMoveEpoch[client]==std::stoi(p[4]))) {
                    if(recovery)r[at].roster.insert(client);
                    Send(at,client,"PONG|"+std::to_string(at)+"|"+p[2]+
                        (p.size()==5?"|"+p[3]+"|"+p[4]:""),true);
                }
            } else if(p[0]=="PONG"&&(p.size()==3||p.size()==5)) {
                auto& x=r[at];int target=std::stoi(p[1]);
                if(x.role!=2||x.target!=target||x.epoch!=std::stoi(p[2]))continue;
                if(x.moveSource>=0&&(p.size()!=5||x.proposal!=std::stoi(p[3])||
                    x.activeMoveEpoch!=std::stoi(p[4])))continue;
                if(x.stage==9) {
                    x.role=0;x.go=target;x.stage=0;x.target=-1;
                    x.dataPauseAt=-1;x.dataPauseUntil=-1;
                    if(x.outageStart>=0){clientOutage+=Now()-x.outageStart;x.outageStart=-1;}
                    Send(at,target,"RBV|"+std::to_string(at)+"|"+
                        std::to_string(x.proposal)+"|"+
                        std::to_string(x.activeMoveEpoch));
                    Log("ROLLBACK_APP_VERIFIED",at,target);continue;
                }
                const bool recovered=x.orphanedAt>=0&&x.recoveryTarget==target;
                const bool demoted=x.stage==8;
                x.role=0;x.go=target;x.stage=0;
                x.readyAt=Now()+(demoted&&x.parentGo==target?
                    std::max(dwellMs,30000):dwellMs);
                x.changes++;
                x.dataPauseAt=-1;x.dataPauseUntil=-1;
                if(x.outageStart>=0){clientOutage+=Now()-x.outageStart;x.outageStart=-1;}
                Log("APP_VERIFY",at,target);
                if(u5Relay)U5StartDelivery(at);
                if(recovered) {
                    Log("RECOVERY_APP_VERIFIED",at,target,
                        "old="+std::to_string(x.recoveryOldGo));
                    x.orphanedAt=-1;x.recoveryOldGo=-1;x.recoveryTarget=-1;
                }
                if(demoted){x.merging=false;Log("GO_DEMOTED_APP_VERIFIED",at,target);}
                else if(!recovered)Send(at,target,"V|"+std::to_string(at)+"|"+
                    std::to_string(x.proposal)+"|"+
                    std::to_string(x.activeMoveEpoch));
            }
        }
    }
