// Dynamic application goals and jobs are delivered only to their owning robot.
    void ApplyGoal(dpgr_integrated::GoalEvent g) {
        auto& x=r[g.id];
        if(g.action=="STOP") {x.goalPaused=true;Log("GOAL_STOP",g.id);return;}
        if(g.action=="RESUME") {x.goalPaused=false;Log("GOAL_RESUME",g.id);return;}
        NS_ABORT_MSG_IF(g.action!="GO"||g.speed<=0,"invalid goal action or speed");
        x.goalX=g.x;x.goalY=g.y;x.speed=g.speed;x.goalDeadline=g.deadlineMs;
        x.goalStarted=Now();x.goalCompleted=-1;x.goalActive=true;x.goalPaused=false;
        Log("GOAL_SET",g.id,-1,"x="+std::to_string(g.x)+";y="+std::to_string(g.y)+
            ";deadline="+std::to_string(g.deadlineMs));
    }
    void MotionTick() {
        constexpr double dt=0.1;
        for(int i=0;i<n;i++) {
            auto& x=r[i];auto p=Pos(i);
            double vx=0,vy=0;
            const double dx=x.goalX-p.x,dy=x.goalY-p.y,dist=std::hypot(dx,dy);
            if(x.goalActive&&!x.goalPaused&&dist>0.05) {
                const double v=std::min(x.speed,dist/dt);
                vx=v*dx/dist;vy=v*dy/dist;
            }
            const double maxDv=acceleration*dt;
            const double delta=std::hypot(vx-x.velocityX,vy-x.velocityY);
            if(delta>maxDv&&delta>0) {
                vx=x.velocityX+(vx-x.velocityX)*maxDv/delta;
                vy=x.velocityY+(vy-x.velocityY)*maxDv/delta;
            }
            p.x+=vx*dt;p.y+=vy*dt;
            x.velocityX=vx;x.velocityY=vy;
            nodes.Get(i)->GetObject<MobilityModel>()->SetPosition(p);
            if(x.goalActive&&std::hypot(x.goalX-p.x,x.goalY-p.y)<=0.05&&
                std::hypot(vx,vy)<=0.15) {
                x.goalActive=false;x.goalCompleted=Now();
                Log("GOAL_COMPLETED",i,-1,"duration_ms="+std::to_string(Now()-x.goalStarted));
            }
            if(x.goalActive&&x.goalDeadline>0&&Now()>x.goalDeadline&&
                Now()-100<=x.goalDeadline)Log("GOAL_DEADLINE_MISS",i,-1,
                    "remaining_m="+std::to_string(std::hypot(x.goalX-p.x,x.goalY-p.y)));
            motionout<<Now()<<','<<i<<','<<p.x<<','<<p.y<<','<<x.goalX<<','<<x.goalY<<','
                <<vx<<','<<vy<<','<<(x.goalActive?1:0)<<','<<(x.goalPaused?1:0)<<','
                <<x.goalDeadline<<','<<x.goalNoPathMs<<','<<ProtocolVersion()<<'\n';
        }
        if(Now()+100<seconds*1000)Simulator::Schedule(MilliSeconds(100),&Engine::MotionTick,this);
    }
    void OnlineGoal(int i) {
        auto& rng=goalRng[i];
        std::uniform_real_distribution<double> step(-4.0,4.0),speed(0.4,1.2);
        auto p=Pos(i);const int64_t duration=5000+static_cast<int64_t>(rng()%5000);
        ApplyGoal({i,Now(),p.x+step(rng),p.y+step(rng),speed(rng),Now()+duration,"GO"});
        const int64_t next=4000+static_cast<int64_t>(rng()%5000);
        if(Now()+next<seconds*1000)
            Simulator::Schedule(MilliSeconds(next),&Engine::OnlineGoal,this,i);
    }
    void OnlineJob(int i) {
        auto& rng=dataRng[i];
        const int flow=i%3;
        const int count=onlineJobIntervalMs>0?1:(flow==0?3:1);
        for(int k=0;k<count;k++) {
            const int offset=1+static_cast<int>(rng()%static_cast<unsigned>(n-1));
            const int dst=(i+offset)%n;
            const int bytes=threePiDirect?onlineBlobBytes:
                (flow==2?4096:(flow==0?512:1024));
            Job j;j.id=static_cast<int>(jobs.size());j.src=i;j.dst=dst;
            j.release=Now();j.deadline=Now()+(threePiDirect?onlineJobDeadlineMs:
                (flow==2?12000:7000));
            j.bytes=bytes;j.priority=static_cast<int>(rng()%3);
            jobs.push_back(j);r[i].ownedJobs.push_back(j.id);Release(i,j.id);
        }
        const int64_t next=onlineJobIntervalMs>0?
            onlineJobIntervalMs/2+
                static_cast<int64_t>(rng()%static_cast<unsigned>(onlineJobIntervalMs)):
            (flow==2?1000:(flow==1?3500:9000));
        if(Now()+next<seconds*1000)
            Simulator::Schedule(MilliSeconds(next),&Engine::OnlineJob,this,i);
    }
    void PacketLog(const std::string& eventName,bool data,int from,int to,
                   const std::string& wire,int hop=0,const std::string& reason="",
                   int actualBytes=-1) {
        if(!phaseB)return;
        NS_ABORT_MSG_IF(data&&eventName=="RX"&&!DataLinkAllowed(from,to,wire),
                        "WFD data RX violated the direct-link matrix");
        const auto p=Split(wire);const std::string type=p.empty()?"?":p[0];
        int msg=-1;
        if((type=="CF"||type=="DF"||type=="DA")&&p.size()>3) {
            try {msg=std::stoi(p[3]);}catch(...) {}
        }
        if(u6Arbiter) {
            const int index=type.rfind("C5",0)==0?2:
                type=="TRANSFER_REQUEST"?10:
                type=="TRANSFER_RESPONSE"?8:-1;
            if(index>=0&&p.size()>static_cast<size_t>(index)) {
                try {msg=std::stoi(p[index]);}catch(...) {}
            }
        }
        packetout<<Now()<<','<<eventName<<','<<(data?"data":"control")<<','
            <<from<<','<<to<<','<<type<<','<<msg<<','<<hop<<','
            <<(actualBytes>=0?actualBytes:static_cast<int>(wire.size()))<<','<<reason<<','<<ProtocolVersion()<<'\n';
    }
    std::string PacketKey(bool data,int from,int to,const std::string& wire)const {
        return std::to_string(data?1:0)+":"+std::to_string(from)+":"+
            std::to_string(to)+":"+wire;
    }
    void MarkUnicastRx(bool data,int from,int to,const std::string& wire) {
        if(!phaseB||from<0)return;
        const auto key=PacketKey(data,from,to,wire);
        auto it=pendingUnicast.find(key);
        if(it!=pendingUnicast.end()&&it->second>0) {
            if(--it->second==0)pendingUnicast.erase(it);
        }
    }
    bool FloodAllowed(int at) {
        auto& x=r[at];
        const int64_t steps=(Now()-x.floodRefillAt)/50;
        if(steps>0) {
            x.floodBudget=std::min(20,x.floodBudget+static_cast<int>(steps));
            x.floodRefillAt+=steps*50;
        }
        if(x.floodBudget<=0)return false;
        --x.floodBudget;return true;
    }
    void DataBroadcast(int a,const std::string& wire) {
        if(r[a].radioDown){PacketLog("DROP",true,a,-1,wire,0,"radio_down");return;}
        r[a].data->SendTo(Create<Packet>(reinterpret_cast<const uint8_t*>(wire.data()),wire.size()),0,
            InetSocketAddress(Ipv4Address("10.94.255.255"),5404));
        PacketLog("TX",true,a,-1,wire);
    }
    void DataHello(int i) {
        if(r[i].role==1)DataBroadcast(i,"DH|"+std::to_string(i)+"|"+
            std::to_string(r[i].epoch)+"|"+std::to_string(++r[i].dataSeq));
        if(Now()+500<seconds*1000)
            Simulator::Schedule(MilliSeconds(503+i%7),&Engine::DataHello,this,i);
    }
    void QueueDataHop(int at,int next,const std::string& wire,int payloadBytes,int hop) {
        auto& x=r[at];
        if(x.dataQueue>=queueLimit) {
            PacketLog("DROP",true,at,next,wire,hop,"queue_full");
            Log("DATA_CONGESTION_DROP",at,next);return;
        }
        ++x.dataQueue;
        const int64_t delay=2+2*x.dataQueue;
        Simulator::Schedule(MilliSeconds(delay),[this,at,next,wire,payloadBytes,hop]() {
            auto& q=r[at];--q.dataQueue;
            if(q.role!=1||!q.dataLinkSeen.count(next)||
               Now()-q.dataLinkSeen[next]>1200) {
                PacketLog("DROP",true,at,next,wire,hop,"data_link_stale");return;
            }
            Send(at,next,wire,true,payloadBytes);
            if(wire.rfind("DF|",0)==0)Log("GO_DATA_HOP",at,next,
                "hop="+std::to_string(hop));
        });
    }
    int NextDataHop(int at,int destGo,int destEpoch)const {
        const auto it=r[at].dataRoutes.find(destGo);
        if(it==r[at].dataRoutes.end()||it->second.epoch!=destEpoch||
           Now()-it->second.seen>1800)return -1;
        const int next=it->second.nextHop;
        if(next<0||next>=n||next==at||!r[at].dataLinkSeen.count(next)||
           Now()-r[at].dataLinkSeen.at(next)>1200)return -1;
        return next;
    }
    void AcceptFragment(int at,int src,int id,int frag,int count,int originGo) {
        if(id<0||count<1||frag<0||frag>=count)return;
        auto& x=r[at];x.dataOrigin[id]=originGo;
        x.receivedFragments[id].insert(frag);
        if(static_cast<int>(x.receivedFragments[id].size())==count)Deliver(at,src,id);
    }
    void RouteFragment(int go,int src,int id,int dst,int bytes,int frag,int count) {
        auto& x=r[go];if(x.role!=1||!x.roster.count(src)||dst<0||dst>=n)return;
        const int payload=std::min(1000,bytes-frag*1000);
        if(payload<=0)return;
        if(x.roster.count(dst)) {
            if(u4Execute&&x.u4Move.active&&x.u4Move.freeze&&
               (src==x.u4Move.mover||dst==x.u4Move.mover)&&
               !x.localTransfers.count(id)) {
                if(frag==0)Log("U4_NEW_TRANSFER_DEFER",go,x.u4Move.mover,
                    "job="+std::to_string(id));
                return;
            }
            if(minimalIdleMove) {
                const bool first=!x.localTransfers.count(id);
                auto& transfer=x.localTransfers[id];
                transfer.src=src;transfer.dst=dst;transfer.bytes=bytes;
                const auto digest=x.peer.demand.find(id);
                transfer.deadline=digest!=x.peer.demand.end()?
                    digest->second.deadline:Now()+180000;
                transfer.forwardedFragments.insert(frag);
                if(first)Log("LOCAL_TRANSFER_START",go,src,
                    "job="+std::to_string(id)+";dst="+std::to_string(dst)+
                    ";unacked_bytes="+std::to_string(bytes));
            }
            if(dst==go)AcceptFragment(go,src,id,frag,count,go);
            else Send(go,dst,"F2|"+std::to_string(go)+"|"+std::to_string(src)+"|"+
                std::to_string(id)+"|"+std::to_string(frag)+"|"+
                std::to_string(count)+"|"+std::to_string(go),true,payload);
            return;
        }
        // Phase C application jobs request service inside one WFD group.
        // The GO mesh remains available for control, but its data route must
        // not make a cross-group job appear delivered without regrouping.
        if(phaseC) {
            if(frag==0)Log("DATA_WAIT_SAME_GROUP",go,dst,
                "job="+std::to_string(id));
            return;
        }
        int destGo=-1,destEpoch=0,next=-1;
        for(const auto& [candidate,b]:x.peer.neighbors)
            if(b.roster.count(dst)&&Now()-b.seen<1800) {
                const int via=NextDataHop(go,candidate,b.epoch);
                if(via>=0){destGo=candidate;destEpoch=b.epoch;next=via;break;}
            }
        if(destGo<0) {Log("DATA_NO_ROUTE",go,dst,"job="+std::to_string(id));return;}
        const int msg=id*64+frag;
        const std::string wire="DF|"+std::to_string(go)+"|"+std::to_string(destGo)+"|"+
            std::to_string(msg)+"|"+std::to_string(relayData?relayHopLimit:1)+"|"+
            std::to_string(src)+"|"+std::to_string(id)+"|"+std::to_string(dst)+"|"+
            std::to_string(bytes)+"|"+std::to_string(frag)+"|"+
            std::to_string(count)+"|"+std::to_string(destEpoch);
        QueueDataHop(go,next,wire,payload,1);
    }
    void MeshAck(int at,int originGo,int src,int id) {
        if(omitSourceImageAck) {
            if(at==originGo) {
                r[at].localTransfers.erase(id);
                r[at].peer.demand.erase(id);
                Log("LOCAL_TRANSFER_COMPLETE",at,src,"job="+std::to_string(id));
            }
            return;
        }
        if(at==originGo) {
            if(minimalIdleMove&&r[at].localTransfers.count(id))
                {r[at].localTransfers[id].receiverAcked=true;
                 Log("LOCAL_TRANSFER_RECEIVER_ACKED",at,src,
                     "job="+std::to_string(id));}
            if(r[at].roster.count(src)) {
                if(src==at)Ack(src,id);
                else Send(at,src,"ACK|"+std::to_string(id),true);
            }
            return;
        }
        auto route=r[at].dataRoutes.find(originGo);
        if(route==r[at].dataRoutes.end())return;
        const int next=NextDataHop(at,originGo,route->second.epoch);
        if(next<0)return;
        const std::string wire="DA|"+std::to_string(at)+"|"+std::to_string(originGo)+"|"+
            std::to_string(id)+"|"+std::to_string(relayData?relayHopLimit:1)+"|"+
            std::to_string(src)+"|"+std::to_string(id)+"|"+
            std::to_string(route->second.epoch);
        QueueDataHop(at,next,wire,0,1);
    }
    bool OnMeshData(int at,int sender,const std::vector<std::string>& p,
                    const std::string& wire) {
        if(p.empty())return false;
        auto& x=r[at];
        if(p[0]=="DH"&&p.size()==4) {
            if(x.role==1&&sender==std::stoi(p[1])&&sender!=at)
                x.dataLinkSeen[sender]=Now();
            return true;
        }
        if(p[0]=="UP"&&p.size()==8) {
            const int src=std::stoi(p[1]);
            if(x.role==1&&sender==src&&x.roster.count(src)&&x.epoch==std::stoi(p[7]))
                RouteFragment(at,src,std::stoi(p[2]),std::stoi(p[3]),
                    std::stoi(p[4]),std::stoi(p[5]),std::stoi(p[6]));
            return true;
        }
        if(p[0]=="F2"&&p.size()==7) {
            if(x.role==0&&sender==std::stoi(p[1])&&x.go==sender)
                AcceptFragment(at,std::stoi(p[2]),std::stoi(p[3]),
                    std::stoi(p[4]),std::stoi(p[5]),std::stoi(p[6]));
            return true;
        }
        if(p[0]=="AR2"&&p.size()==4) {
            const int src=std::stoi(p[1]),id=std::stoi(p[2]);
            if(x.role==1&&x.roster.count(sender)) {
                U6ImageDone(at,id);
                MeshAck(at,std::stoi(p[3]),src,id);
            }
            return true;
        }
        if(p[0]=="DONE"&&p.size()==2) {
            const int id=std::stoi(p[1]);
            if(x.role==1&&x.roster.count(sender)&&
               x.localTransfers.count(id)&&x.localTransfers[id].src==sender) {
                x.localTransfers.erase(id);
                Log("LOCAL_TRANSFER_ACKED",at,sender,"job="+p[1]);
            }
            return true;
        }
        if(p[0]=="DF"&&p.size()==12) {
            if(x.role!=1||sender<0||!x.peer.neighbors.count(sender)||
               x.peer.neighbors[sender].via!=-1||
               Now()-x.peer.neighbors[sender].seen>1500)return true;
            x.dataLinkSeen[sender]=Now();
            const int origin=std::stoi(p[1]),destGo=std::stoi(p[2]),
                msg=std::stoi(p[3]),ttl=std::stoi(p[4]);
            const int64_t key=static_cast<int64_t>(origin)*100000000+msg;
            if(ttl<1||origin<0||origin>=n||
               (x.seenData.count(key)&&Now()-x.seenData[key]<1000)) {
                PacketLog("DROP",true,sender,at,wire,0,"duplicate_or_ttl");return true;
            }
            x.seenData[key]=Now();
            const int src=std::stoi(p[5]),id=std::stoi(p[6]),dst=std::stoi(p[7]),
                bytes=std::stoi(p[8]),frag=std::stoi(p[9]),count=std::stoi(p[10]),
                destEpoch=std::stoi(p[11]);
            if(destGo==at) {
                if(x.epoch!=destEpoch||!x.roster.count(dst)) {
                    PacketLog("DROP",true,sender,at,wire,0,"dest_epoch_or_roster");return true;
                }
                if(dst==at)AcceptFragment(at,src,id,frag,count,origin);
                else {
                    x.dataOrigin[id]=origin;
                    Send(at,dst,"F2|"+std::to_string(at)+"|"+std::to_string(src)+"|"+
                        std::to_string(id)+"|"+std::to_string(frag)+"|"+
                        std::to_string(count)+"|"+std::to_string(origin),true,
                        std::min(1000,bytes-frag*1000));
                }
            } else if(relayData&&ttl>1) {
                const int next=NextDataHop(at,destGo,destEpoch);
                if(next<0){PacketLog("DROP",true,at,destGo,wire,0,"route_stale");return true;}
                auto f=p;f[4]=std::to_string(ttl-1);std::string out=f[0];
                for(size_t k=1;k<f.size();k++)out+='|'+f[k];
                QueueDataHop(at,next,out,std::min(1000,bytes-frag*1000),
                    relayHopLimit-ttl+2);
            } else PacketLog("DROP",true,at,destGo,wire,0,"relay_disabled_or_ttl");
            return true;
        }
        if(p[0]=="DA"&&p.size()==8) {
            if(x.role!=1||sender<0||!x.peer.neighbors.count(sender)||
               x.peer.neighbors[sender].via!=-1||
               Now()-x.peer.neighbors[sender].seen>1500)return true;
            x.dataLinkSeen[sender]=Now();
            const int target=std::stoi(p[2]),ttl=std::stoi(p[4]),
                src=std::stoi(p[5]),id=std::stoi(p[6]),epoch=std::stoi(p[7]);
            if(target==at) {
                if(x.epoch==epoch&&x.roster.count(src)) {
                    if(src==at)Ack(src,id);
                    else Send(at,src,"ACK|"+std::to_string(id),true);
                }
            } else if(relayData&&ttl>1) {
                const int next=NextDataHop(at,target,epoch);
                if(next>=0) {
                    auto f=p;f[4]=std::to_string(ttl-1);std::string out=f[0];
                    for(size_t k=1;k<f.size();k++)out+='|'+f[k];
                    QueueDataHop(at,next,out,0,relayHopLimit-ttl+2);
                }
            }
            return true;
        }
        return false;
    }
