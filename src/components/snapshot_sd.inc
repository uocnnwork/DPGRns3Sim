// U1: packet-derived, one-hop GO snapshot cache. This cache is intentionally
// separate from the legacy HELLO roster used by the unchanged N4 policy.
    static int Cm(double metres) {return static_cast<int>(std::lround(metres*100));}
    static double Metres(const std::string& cm) {return std::stod(cm)/100.0;}
    void RefreshSnapshotEpoch(int go) {
        if(!u1Snapshot||r[go].role!=1)return;
        auto& x=r[go];
        std::string signature=std::to_string(x.epoch)+":";
        for(int member:x.roster)signature+=std::to_string(member)+",";
        if(signature!=x.snapshotMembershipSignature) {
            x.snapshotMembershipSignature=signature;
            ++x.snapshotEpoch;
            x.lastSnapshotAt=-1;
            Log("SNAPSHOT_EPOCH_ADVANCE",go,-1,
                "epoch="+std::to_string(x.snapshotEpoch)+
                ";members="+std::to_string(x.roster.size()));
        }
    }
    std::string SnapshotMemberWire(int go,int id) {
        const auto& x=r[go];SnapshotMember m;m.id=id;
        if(id==go) {
            m.positionKnown=x.ownObservation.seen>=0;
            m.x=x.ownObservation.x;m.y=x.ownObservation.y;
            m.vx=x.velocityX;m.vy=x.velocityY;
            m.goalX=x.goalX;m.goalY=x.goalY;m.goalSpeed=x.speed;
            m.ageMs=std::max<int64_t>(0,Now()-x.ownObservation.seen);
            m.uncertaintyM=forecastErrorM;
            m.readyAt=x.readyAt;
            for(const auto& [jid,intent]:x.releasedIntent)
                if(intent.deadline>Now()) {m.queuedBytes+=intent.bytes;++m.demandCount;}
        } else {
            auto it=x.peer.status.find(id);
            if(it!=x.peer.status.end()&&it->second.epoch==x.epoch) {
                const auto& s=it->second;
                m.ageMs=std::max<int64_t>(0,Now()-s.observedAt);
                m.positionKnown=Now()-s.seen<=1300&&m.ageMs<=1500;
                m.x=s.x;m.y=s.y;m.vx=s.vx;m.vy=s.vy;
                m.goalX=s.goalX;m.goalY=s.goalY;m.goalSpeed=s.goalSpeed;
                m.uncertaintyM=s.uncertaintyM+forecastErrorM+
                    std::hypot(s.vx,s.vy)*m.ageMs/1000.0;
                m.busy=s.busy;m.queuedBytes=s.queuedBytes;
                m.readyAt=s.readyAt;
            }
            for(const auto& [jid,d]:x.peer.demand)
                if(d.src==id&&d.deadline>Now()&&Now()-d.seen<=d.ttlMs)
                    ++m.demandCount;
        }
        for(const auto& [jid,transfer]:x.localTransfers)
            if((transfer.src==id||transfer.dst==id)&&
               !transfer.receiverAcked&&transfer.deadline>Now())m.busy=true;
        m.busy=m.busy||m.queuedBytes>0;
        return std::to_string(m.id)+','+std::to_string(m.positionKnown?1:0)+','+
            std::to_string(Cm(m.x))+','+std::to_string(Cm(m.y))+','+
            std::to_string(Cm(m.vx))+','+std::to_string(Cm(m.vy))+','+
            std::to_string(Cm(m.goalX))+','+std::to_string(Cm(m.goalY))+','+
            std::to_string(Cm(m.goalSpeed))+','+std::to_string(m.ageMs)+','+
            std::to_string(Cm(m.uncertaintyM))+','+std::to_string(m.busy?1:0)+','+
            std::to_string(m.queuedBytes)+','+std::to_string(m.demandCount)+','+
            std::to_string(m.readyAt);
    }
    std::string SnapshotHeader(int go,int seq,int part,int total) {
        const auto& x=r[go];const auto p=x.ownObservation;
        return "GS|1|"+snapshotRunId+"|"+std::to_string(go)+"|"+
            std::to_string(go)+"|"+std::to_string(x.snapshotEpoch)+"|"+
            std::to_string(seq)+"|"+std::to_string(Now())+"|"+
            std::to_string(snapshotTtlMs)+"|"+std::to_string(x.capacity)+"|"+
            std::to_string(Cm(p.x))+"|"+std::to_string(Cm(p.y))+"|"+
            std::to_string(part)+"|"+std::to_string(total)+"|";
    }
    void EmitSnapshot(int go) {
        if(!u1Snapshot||r[go].role!=1||r[go].radioDown)return;
        RefreshSnapshotEpoch(go);
        auto& x=r[go];
        std::vector<std::string> records;
        for(int member:x.roster)records.push_back(SnapshotMemberWire(go,member));
        std::string signature=std::to_string(x.snapshotEpoch)+":";
        for(const auto& record:records) {
            const auto f=Split(record,',');
            // Age and centimetre movement change on every STATUS. Only
            // membership, busy/demand state and metre-scale movement trigger
            // an early update; the period refreshes fine position regularly.
            signature+=f[0]+":"+f[1]+":"+
                std::to_string(std::stoi(f[2])/100)+":"+
                std::to_string(std::stoi(f[3])/100)+":"+
                f[11]+":"+f[13]+";";
        }
        if(x.lastSnapshotAt>=0&&Now()-x.lastSnapshotAt<snapshotPeriodMs&&
           signature==x.lastSnapshotSignature)return;
        // Changes are coalesced to at most one update per 500 ms; periodic
        // refresh is guaranteed even when the roster and positions are static.
        if(x.lastSnapshotAt>=0&&Now()-x.lastSnapshotAt<500)return;
        x.lastSnapshotAt=Now();x.lastSnapshotSignature=signature;
        const int seq=++x.snapshotSeq;
        const size_t budget=768;
        const size_t headerReserve=SnapshotHeader(go,seq,9999,9999).size();
        NS_ABORT_MSG_IF(headerReserve>=budget,"snapshot header exceeds SD envelope");
        std::vector<std::string> chunks;std::string current;
        for(const auto& record:records) {
            NS_ABORT_MSG_IF(headerReserve+record.size()>budget,
                            "single snapshot member exceeds SD envelope");
            if(!current.empty()&&headerReserve+current.size()+1+record.size()>budget) {
                chunks.push_back(current);current.clear();
            }
            if(!current.empty())current+=';';
            current+=record;
        }
        if(!current.empty())chunks.push_back(current);
        for(const auto& [peer,neighbor]:x.peer.neighbors) {
            if(peer==go||neighbor.via!=-1||Now()-neighbor.seen>1500)continue;
            for(size_t part=0;part<chunks.size();++part) {
                std::string wire=SnapshotHeader(go,seq,static_cast<int>(part),
                    static_cast<int>(chunks.size()))+chunks[part];
                NS_ABORT_MSG_IF(wire.size()>budget,"snapshot SD payload exceeds 768 B");
                if(u6Arbiter)Log("U7_SD_WIRE",go,peer,
                    "kind=GS;txn=-1;demand=-1;bytes="+
                    std::to_string(wire.size())+";hex="+U7WireHex(wire));
                Send(go,peer,wire);
                Log("SNAPSHOT_SD_TX",go,peer,"epoch="+std::to_string(x.snapshotEpoch)+
                    ";seq="+std::to_string(seq)+";part="+std::to_string(part)+
                    ";total="+std::to_string(chunks.size())+
                    ";bytes="+std::to_string(wire.size()));
            }
        }
    }
    int SnapshotOwner(int at,int member,int64_t* ageMs=nullptr)const {
        int owner=-1;
        for(const auto& [go,s]:r[at].peer.snapshots) {
            const auto neighbor=r[at].peer.neighbors.find(go);
            if(Now()>s.expiresAt||neighbor==r[at].peer.neighbors.end()||
               neighbor->second.snapshotEpoch!=s.epoch||
               Now()-neighbor->second.seen>1500||!s.members.count(member))continue;
            if(owner>=0&&owner!=go)return -2; // conflicting valid owners: HOLD
            owner=go;if(ageMs)*ageMs=Now()-s.generatedAt;
        }
        return owner;
    }
    void ReceiveSnapshot(int at,int sender,const std::vector<std::string>& p,
                         size_t wireBytes) {
        if(!u1Snapshot)return;
        auto reject=[this,at,sender](const std::string& why) {
            Log("SNAPSHOT_SD_REJECT",at,sender,"reason="+why);
        };
        if(p.size()!=15||r[at].role!=1||sender<0||p[1]!="1"||
           p[2]!=snapshotRunId) {reject("format_role_or_run");return;}
        try {
            const int go=std::stoi(p[3]),group=std::stoi(p[4]),
                seq=std::stoi(p[6]),
                ttl=std::stoi(p[8]),capacity=std::stoi(p[9]),
                part=std::stoi(p[12]),total=std::stoi(p[13]);
            const int64_t epoch=std::stoll(p[5]);
            const int64_t generated=std::stoll(p[7]);
            auto neighbor=r[at].peer.neighbors.find(go);
            if(go!=sender||group!=go||go==at||epoch<1||seq<1||
               ttl<1||ttl>60000||capacity<1||total<1||total>100||
               part<0||part>=total||wireBytes>768||
               generated>Now()+clockGuardMs||Now()-generated>=ttl||
               neighbor==r[at].peer.neighbors.end()||neighbor->second.via!=-1||
               neighbor->second.snapshotEpoch!=epoch||Now()-neighbor->second.seen>1500) {
                reject("stale_or_invalid_sender");return;
            }
            auto& cache=r[at].peer;
            auto previous=cache.snapshots.find(go);
            if(previous!=cache.snapshots.end()&&previous->second.epoch==epoch&&
               previous->second.seq>=seq) {reject("duplicate_or_old_seq");return;}
            auto& assembly=cache.snapshotParts[go];
            if(assembly.seq!=seq||assembly.epoch!=epoch) {
                if(assembly.epoch==epoch&&assembly.seq>seq) {
                    reject("reordered_old_seq");return;
                }
                assembly={};assembly.epoch=epoch;assembly.seq=seq;
                assembly.total=total;assembly.generatedAt=generated;
                assembly.expiresAt=generated+ttl;
            }
            if(assembly.total!=total||assembly.generatedAt!=generated||
               assembly.parts.count(part)) {reject("fragment_conflict_or_duplicate");return;}
            assembly.parts[part]=p[14];
            Log("SNAPSHOT_SD_PART_RX",at,go,"seq="+std::to_string(seq)+
                ";part="+std::to_string(part)+";total="+std::to_string(total)+
                ";bytes="+std::to_string(wireBytes)+
                ";age_ms="+std::to_string(Now()-generated));
            if(static_cast<int>(assembly.parts.size())!=total)return;
            GoSnapshot snap;snap.go=go;snap.epoch=epoch;snap.seq=seq;
            snap.capacity=capacity;snap.generatedAt=generated;
            snap.receivedAt=Now();snap.expiresAt=generated+ttl;
            snap.x=Metres(p[10]);snap.y=Metres(p[11]);
            for(int k=0;k<total;k++)for(const auto& raw:Split(assembly.parts.at(k),';')) {
                auto f=Split(raw,',');
                if(f.size()!=15) {cache.snapshotParts.erase(go);reject("member_format");return;}
                SnapshotMember m;m.id=std::stoi(f[0]);m.positionKnown=std::stoi(f[1])!=0;
                m.x=Metres(f[2]);m.y=Metres(f[3]);m.vx=Metres(f[4]);m.vy=Metres(f[5]);
                m.goalX=Metres(f[6]);m.goalY=Metres(f[7]);m.goalSpeed=Metres(f[8]);
                m.ageMs=std::stoll(f[9]);m.uncertaintyM=Metres(f[10]);
                m.busy=std::stoi(f[11])!=0;m.queuedBytes=std::stoi(f[12]);
                m.demandCount=std::stoi(f[13]);
                m.readyAt=std::stoll(f[14]);
                if(m.id<0||m.id>=n||snap.members.count(m.id)) {
                    cache.snapshotParts.erase(go);reject("duplicate_or_bad_member");return;
                }
                snap.members[m.id]=m;
            }
            cache.snapshotParts.erase(go);
            if(!snap.members.count(go)||snap.members.size()>static_cast<size_t>(capacity)) {
                reject("invalid_roster");return;
            }
            cache.snapshots[go]=std::move(snap);
            size_t knownPositions=0;
            for(const auto& [id,m]:cache.snapshots[go].members)
                if(m.positionKnown)++knownPositions;
            Log("SNAPSHOT_SD_COMMIT",at,go,"epoch="+std::to_string(epoch)+
                ";seq="+std::to_string(seq)+";members="+
                std::to_string(cache.snapshots[go].members.size())+
                ";known_positions="+std::to_string(knownPositions)+
                ";age_ms="+std::to_string(Now()-generated));
            for(const auto& [id,m]:cache.snapshots[go].members) {
                const int owner=SnapshotOwner(at,id);
                Log(owner==-2?"SNAPSHOT_OWNER_CONFLICT":"SNAPSHOT_OWNER_KNOWN",
                    at,id,"owner="+std::to_string(owner)+
                    ";age_ms="+std::to_string(Now()-generated));
            }
        } catch(const std::exception&) {reject("parse_error");}
    }
    void SnapshotTick() {
        if(!u1Snapshot)return;
        for(int at=0;at<n;at++)if(r[at].role==1) {
            auto& cache=r[at].peer;
            for(auto it=cache.snapshots.begin();it!=cache.snapshots.end();) {
                auto neighbor=cache.neighbors.find(it->first);
                if(Now()>it->second.expiresAt||neighbor==cache.neighbors.end()||
                   neighbor->second.snapshotEpoch!=it->second.epoch||
                   Now()-neighbor->second.seen>1500) {
                    Log("SNAPSHOT_SD_EXPIRE",at,it->first,
                        "epoch="+std::to_string(it->second.epoch));
                    it=cache.snapshots.erase(it);
                } else ++it;
            }
            for(auto it=cache.snapshotParts.begin();it!=cache.snapshotParts.end();)
                if(Now()>it->second.expiresAt)it=cache.snapshotParts.erase(it);
                else ++it;
            // U6 spreads GO SD advertisements over the 500 ms tick. With
            // several GOs, simultaneous snapshots can collide at the PHY
            // even when each GO independently satisfies its SD budget.
            if(u6Arbiter) {
                const int go=at;
                Simulator::Schedule(MilliSeconds((at*73)%480),[this,go]() {
                    if(r[go].role==1)EmitSnapshot(go);
                });
            } else EmitSnapshot(at);
            if(Now()>=nextSnapshotOwnerAuditAt) {
                for(int member=0;member<n;member++)if(!r[at].roster.count(member)) {
                    int64_t age=-1;const int owner=SnapshotOwner(at,member,&age);
                    Log("SNAPSHOT_OWNER_QUERY",at,member,
                        "owner="+std::to_string(owner)+
                        ";age_ms="+std::to_string(age));
                }
            }
        }
        if(Now()>=nextSnapshotOwnerAuditAt)
            nextSnapshotOwnerAuditAt=Now()+snapshotPeriodMs;
        if(Now()+500<seconds*1000)
            Simulator::Schedule(MilliSeconds(500),&Engine::SnapshotTick,this);
    }
