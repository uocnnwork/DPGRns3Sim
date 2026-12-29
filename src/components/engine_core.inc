// Internal component of the single integrated Engine.
    int64_t Now()const{return Simulator::Now().GetMilliSeconds();}
    const char* ProtocolVersion()const{return u6Arbiter?"u6-local-arbiter-v1":
        u5Relay?"u5-relay-custody-v1":
        u4Execute?"u4-safe-move-v1":
        u3Transfer?"u3-transfer-sd-v1":
        u2Candidates?"u2-candidates-v1":
        u1Snapshot?"u1-snapshot-v1":
        minimalIdleMove?"n1-minimal-idle-v1":"legacy-integrated-v1";}
    void Log(const std::string& kind,int a,int b=-1,const std::string& detail="") {
        event<<Now()<<','<<kind<<','<<a<<','<<b<<",\""<<detail<<"\","<<ProtocolVersion()<<'\n';
        if(phaseB)event.flush();
        if(eventAudit)Simulator::ScheduleNow(&Engine::EventAudit,this,kind,a,b);
    }
    bool ExpectedLinkLossTransition(int i,int owners,int owner)const {
        if(phaseC&&owners==0&&r[i].role==0&&r[i].stage==6&&
           r[i].go>=0&&r[i].go<n&&r[i].slot>=0&&
           Now()>=r[i].slot&&Now()-r[i].slot<=100) {
            // The old GO removes the member on LEAVE, then the LA packet
            // reaches the client on the radio. This sub-100-ms gap is an
            // in-flight detach, not an orphaned client.
            return true;
        }
        if(u4Execute&&owners==0&&r[i].role==0&&r[i].stage==6&&
           r[i].go>=0&&r[i].go<n) {
            const auto& move=r[r[i].go].u4Move;
            // LEAVE_ACK and the client's DETACH are separate radio events.
            // This short no-owner gap is expected; overlap is never allowed.
            if(move.active&&move.permit&&move.mover==i&&
               move.leaveAckAt>=0&&Now()-move.leaveAckAt<=100)return true;
        }
        if(!phaseC||!(onlineGoals||n4Workload)||owners>1)return false;
        const auto& x=r[i];
        if(x.role==3&&owners==1&&owner==x.recoveryOldGo&&
           x.orphanedAt>=0&&Now()-x.orphanedAt<6500)return true;
        if(x.role==3&&owners==1&&owner==x.recoveryTarget&&
           x.orphanedAt>=0&&r[owner].recoveryPending.count(i)&&
           r[owner].recoveryPending.at(i)>=Now())return true;
        if(x.role==0&&owners==0&&x.go>=0&&x.go<n&&r[x.go].role==1) {
            const auto expired=r[x.go].recentLeaseExpiredAt.find(i);
            if(expired!=r[x.go].recentLeaseExpiredAt.end()&&
               Now()-expired->second<5000)return true;
            const auto contact=r[x.go].lastClientContactAt.find(i);
            const int64_t age=contact==r[x.go].lastClientContactAt.end()?
                Now():Now()-contact->second;
            // The client notices either the next HELLO plus a 1-s missing-
            // roster debounce or the 4-s parent-HELLO timeout. Allow at most
            // 5 s from GO lease expiry, never an indefinitely stale member.
            return age>5000&&age<12000;
        }
        return false;
    }
    void EventAudit(std::string kind,int a,int b) {
        for(int i=0;i<n;i++) {
            const auto& x=r[i];int owners=0,owner=-1;
            for(int j=0;j<n;j++)if(r[j].roster.count(i)){++owners;owner=j;}
            bool bad=owners>1||(x.role==0&&(owners!=1||owner!=x.go)&&
                !ExpectedLinkLossTransition(i,owners,owner))||
                (x.role==1&&(owners!=1||owner!=i||x.go!=i||
                   x.roster.size()>static_cast<size_t>(x.capacity)))||
                (x.role==3&&owners!=0&&
                 !ExpectedLinkLossTransition(i,owners,owner));
            if(bad){++unsafe;
                if(owners>1)++overlap;
                violationout<<Now()<<','<<kind<<','<<a<<','<<b<<','<<i<<','
                            <<x.role<<','<<x.go<<','<<owners<<','<<owner<<','<<ProtocolVersion()<<'\n';
            }
        }
    }
    Vector Pos(int i)const{return nodes.Get(i)->GetObject<MobilityModel>()->GetPosition();}
    void Load() {
        jobs=dpgr_integrated::ReadJobs(input+"/jobs.csv");
        r.resize(n);ip.resize(n);
        for(int i=0;i<n;i++) {r[i].id=i;r[i].go=(i/5)*5;r[i].role=i%5==0?1:0;
            if(r[i].role==1){r[i].go=i;r[i].capacity=6;r[i].roster.insert(i);}
        }
        const auto initial=dpgr_integrated::ReadInitial(input+"/initial_groups.csv");
        if(!initial.empty()) {
            NS_ABORT_MSG_IF(static_cast<int>(initial.size())!=n,"initial_groups must list every robot");
            std::set<int> seen;
            for(const auto& row:initial) {
                NS_ABORT_MSG_IF(row.id<0||row.id>=n||!seen.insert(row.id).second||
                    row.go<0||row.go>=n||(row.role!=0&&row.role!=1)||row.capacity<1,
                    "invalid initial_groups row");
                auto& x=r[row.id];x.go=row.go;x.role=row.role;x.capacity=row.capacity;
                x.roster.clear();
            }
            for(int i=0;i<n;i++)
                NS_ABORT_MSG_IF((r[i].role==1&&r[i].go!=i)||
                    (r[i].role==0&&r[r[i].go].role!=1),"initial_groups owner mismatch");
        }
        for(int i=0;i<n;i++)r[i].roster.clear();
        for(int i=0;i<n;i++)if(r[i].role==1)r[i].roster.insert(i);
        for(int i=0;i<n;i++)if(r[i].role==0)r[r[i].go].roster.insert(i);
        if(phaseC) {
            std::set<int> capableIds;
            for(const auto& row:dpgr_integrated::ReadCapabilities(input+"/capabilities.csv")) {
                NS_ABORT_MSG_IF(row.id<0||row.id>=n||!capableIds.insert(row.id).second||
                    (row.canLead!=0&&row.canLead!=1)||row.maxGoCapacity<1||
                    row.resource<0||row.resource>100,"invalid capabilities row");
                r[row.id].canLead=row.canLead!=0;
                r[row.id].maxGoCapacity=row.maxGoCapacity;
                r[row.id].resource=row.resource;
            }
        }
        for(auto& j:jobs) {
            NS_ABORT_MSG_IF(j.src<0||j.src>=n||j.dst<0||j.dst>=n||j.id<0||
                j.id>=static_cast<int>(jobs.size()),"R4 malformed job");
            if(j.src!=disabledSource) {
                r[j.src].ownedJobs.push_back(j.id);
                Simulator::Schedule(MilliSeconds(j.release),&Engine::Release,this,j.src,j.id);
            } else j.enabled=false;
        }
        goalRng.resize(n);dataRng.resize(n);lastQueueBytes.assign(n,0);
        for(int i=0;i<n;i++) {
            goalRng[i].seed(static_cast<uint32_t>(seed*65537u+i*9949u+17u));
            dataRng[i].seed(static_cast<uint32_t>(seed*65537u+i*10103u+31u));
        }
        event.open(output+"-events.csv");summary.open(output+"-summary.csv");
        jobout.open(output+"-jobs.csv");series.open(output+"-series.csv");
        robotout.open(output+"-robots.csv");
        if(phaseB) {packetout.open(output+"-packets.csv");motionout.open(output+"-motion.csv");
            stateout.open(output+"-state.csv");}
        if(eventAudit)violationout.open(output+"-violations.csv");
        NS_ABORT_MSG_IF(!event||!summary||!jobout||!series||!robotout||
            (phaseB&&(!packetout||!motionout||!stateout))||
            (eventAudit&&!violationout),"integrated output unavailable");
        std::ofstream runManifest(output+"-manifest.json");
        NS_ABORT_MSG_IF(!runManifest,"integrated manifest unavailable");
        runManifest<<"{\"protocol_version\":\""
                   <<ProtocolVersion()
                   <<"\",\"node_count\":"<<n<<",\"seed\":"<<seed
                   <<",\"three_pi_direct\":"<<(threePiDirect?"true":"false")
                   <<",\"relay_control\":"<<(relayControl?"true":"false")
                   <<",\"relay_data\":"<<(relayData?"true":"false")
                   <<",\"n4_workload\":"<<(n4Workload?"true":"false")
                   <<",\"demand_only\":"<<(demandOnly?"true":"false")
                   <<",\"fixed_cluster\":"<<(fixedCluster?"true":"false")
                   <<",\"u1_snapshot\":"<<(u1Snapshot?"true":"false")
                   <<",\"u2_candidates\":"<<(u2Candidates?"true":"false")
                   <<",\"u3_transfer\":"<<(u3Transfer?"true":"false")
                   <<",\"u4_execute\":"<<(u4Execute?"true":"false")
                   <<",\"u5_relay\":"<<(u5Relay?"true":"false")
                   <<",\"u6_arbiter\":"<<(u6Arbiter?"true":"false")
                   <<",\"omit_source_image_ack\":"<<(omitSourceImageAck?"true":"false")
                   <<",\"u8_allow_dst_move\":"<<(u8AllowDstMove?"true":"false")
                   <<",\"u8_allow_carry_relay\":"<<(u8AllowCarryRelay?"true":"false")
                   <<",\"u6_coverage_hysteresis_ms\":"<<u6CoverageHysteresisMs
                   <<",\"u6_coverage_dwell_ms\":"<<u6CoverageDwellMs
                   <<",\"u6_sd_budget\":"<<u6SdBudget
                   <<",\"u6_sd_window_ms\":"<<u6SdWindowMs
                   <<",\"u6_max_open_sd\":"<<u6MaxOpenSd
                   <<",\"u5_custody_extra_delay_ms\":"<<u5CustodyExtraDelayMs
                   <<",\"u2_relay_buffer_bytes\":"<<u2RelayBufferBytes
                   <<",\"snapshot_period_ms\":"<<snapshotPeriodMs
                   <<",\"snapshot_ttl_ms\":"<<snapshotTtlMs
                   <<",\"snapshot_run_id\":\""<<snapshotRunId<<"\"}\n";
        event<<"time_ms,event,node,peer,detail,protocol_version\n";
        jobout<<"job_id,src,dst,release_ms,deadline_ms,bytes,priority,timely,acked,received_at_ms,acked_at_ms,protocol_version\n";
        series<<"time_ms,offered_bytes,timely_bytes,acked_bytes,active_go,partitioned,unserved_ms,protocol_version\n";
        robotout<<"robot_id,deficit,role_changes,holds,rescue_after_hold_ack,go_uptime_ms,final_role,protocol_version\n";
        if(phaseB) {
            packetout<<"time_ms,event,plane,from,to,type,msg_id,hop,bytes,reason,protocol_version\n";
            motionout<<"time_ms,robot_id,actual_x,actual_y,desired_x,desired_y,vx,vy,active,paused,deadline_ms,no_path_ms,protocol_version\n";
            stateout<<"time_ms,robot_id,role,go,epoch,stage,target,roster,queue_bytes,lease_ms,slot_ms,radio_down,protocol_version\n";
        }
        if(eventAudit)violationout<<"time_ms,event,node,peer,robot_id,role,go,owner_count,owner,protocol_version\n";
    }
    void Setup() {
        nodes.Create(n);MobilityHelper motion;auto alloc=CreateObject<ListPositionAllocator>();
        for(int i=0;i<n;i++)alloc->Add(Vector(0,0,0));
        motion.SetPositionAllocator(alloc);motion.SetMobilityModel("ns3::ConstantPositionMobilityModel");motion.Install(nodes);
        for(const auto& sample:dpgr_integrated::ReadMotion(input+"/motion.csv")) {
            NS_ABORT_MSG_IF(sample.id<0||sample.id>=n,"motion robot ID out of range");
            if(phaseB&&sample.timeMs>0)continue;
            Vector p(sample.x,sample.y,0);
            Simulator::Schedule(MilliSeconds(sample.timeMs),[this,id=sample.id,p]() {
                nodes.Get(id)->GetObject<MobilityModel>()->SetPosition(p);
            });
        }
        if(phaseB&&!onlineGoals)for(const auto& g:dpgr_integrated::ReadGoals(input+"/goals.csv")) {
            NS_ABORT_MSG_IF(g.id<0||g.id>=n||g.timeMs<0,"goal row invalid");
            Simulator::Schedule(MilliSeconds(g.timeMs),&Engine::ApplyGoal,this,g);
        }
        WifiHelper wifi;wifi.SetStandard(threePiDirect?WIFI_STANDARD_80211g:WIFI_STANDARD_80211a);
        wifi.SetRemoteStationManager("ns3::ConstantRateWifiManager","DataMode",
            StringValue(threePiDirect?"ErpOfdmRate24Mbps":"OfdmRate24Mbps"),
            "ControlMode",StringValue(threePiDirect?"ErpOfdmRate6Mbps":"OfdmRate6Mbps"));
        YansWifiChannelHelper channel;channel.SetPropagationDelay("ns3::ConstantSpeedPropagationDelayModel");
        channel.AddPropagationLoss("ns3::FixedRssLossModel","Rss",DoubleValue(-55));
        channel.AddPropagationLoss("ns3::RangePropagationLossModel","MaxRange",DoubleValue(radioRangeM));
        YansWifiPhyHelper phy;phy.SetChannel(channel.Create());
        phy.Set("ChannelSettings",StringValue(threePiDirect?
            "{1, 20, BAND_2_4GHZ, 0}":"{36, 20, BAND_5GHZ, 0}"));
        WifiMacHelper mac;mac.SetType("ns3::AdhocWifiMac");auto dev=wifi.Install(phy,mac,nodes);
        InternetStackHelper stack;stack.Install(nodes);Ipv4AddressHelper addresses;
        addresses.SetBase("10.94.0.0","255.255.0.0");auto assigned=addresses.Assign(dev);
        // Robot identities/MACs are fixed for the run. Populate ns-3's ARP
        // cache so an asymmetric ARP timeout cannot masquerade as a failed
        // GO-to-client radio link. Role and membership checks still gate all
        // application traffic; this does not create a WFD association.
        NeighborCacheHelper neighborCache;
        neighborCache.PopulateNeighborCache(assigned);
        for(int i=0;i<n;i++) {
            ip[i]=assigned.GetAddress(i);
            auto c=Socket::CreateSocket(nodes.Get(i),UdpSocketFactory::GetTypeId());
            NS_ABORT_MSG_IF(c->Bind(InetSocketAddress(Ipv4Address::GetAny(),4404))!=0,"control bind");
            c->SetAllowBroadcast(true);c->SetRecvCallback(MakeBoundCallback(&Engine::CtrlCb,this,i));r[i].control=c;
            auto d=Socket::CreateSocket(nodes.Get(i),UdpSocketFactory::GetTypeId());
            NS_ABORT_MSG_IF(d->Bind(InetSocketAddress(Ipv4Address::GetAny(),5404))!=0,"data bind");
            if(phaseB)d->SetAllowBroadcast(true);
            d->SetRecvCallback(MakeBoundCallback(&Engine::DataCb,this,i));r[i].data=d;
        }
    }
    static void CtrlCb(Engine* e,int i,Ptr<Socket> s){e->OnControl(i,s);}
    static void DataCb(Engine* e,int i,Ptr<Socket> s){e->OnData(i,s);}
