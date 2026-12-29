// Internal component of the single integrated Engine.
    void Audit() {
        int active=0,part=0;
        for(int i=0;i<n;i++) {
            auto& x=r[i];int count=0,owner=-1;
            for(int j=0;j<n;j++)if(r[j].roster.count(i)){++count;owner=j;}
            if(phaseB) {
                std::ostringstream members;
                for(int member:x.roster) {if(members.tellp()>0)members<<'|';members<<member;}
                stateout<<Now()<<','<<i<<','<<x.role<<','<<x.go<<','<<x.epoch<<','
                        <<x.stage<<','<<x.target<<','<<members.str()<<','<<x.dataQueue<<','
                        <<x.lease<<','<<x.slot<<','<<x.radioDown<<','<<ProtocolVersion()<<'\n';
            }
            if(count>1)++overlap;
            if(x.role==1){++active;
                if(count!=1||x.go!=i||x.roster.size()>static_cast<size_t>(x.capacity))++unsafe;}
            if(x.role==0&&(count!=1||x.go<0)&&
               !ExpectedLinkLossTransition(i,count,owner))++unsafe;
            if(x.role==3){++part;partitionMs+=1000;}
            if(x.role==2&&count>1)++unsafe;
            if(x.role==2&&count==1&&x.stage!=2&&x.stage!=6&&x.stage!=7&&
               x.stage!=8&&x.stage!=9)++unsafe;
            if(x.role==3&&count!=0&&
               !ExpectedLinkLossTransition(i,count,owner))++unsafe;
            if(x.role==0&&std::hypot(Pos(i).x-Pos(x.go).x,Pos(i).y-Pos(x.go).y)>radioRangeM)
                unservedMs+=1000;
        }
        const auto totals=dpgr_integrated::SummarizeJobs(jobs,Now());
        series<<Now()<<','<<totals.offered<<','<<totals.timely<<','<<totals.acked
              <<','<<active<<','<<part<<','<<unservedMs<<','<<ProtocolVersion()<<'\n';
        if(Now()+1000<seconds*1000)Simulator::Schedule(Seconds(1),&Engine::Audit,this);
    }
    void Finish() {
        const auto totals=dpgr_integrated::SummarizeJobs(jobs,Now(),true);
        int enabledJobs=0;
        for(const auto& j:jobs){
            if(!j.enabled)continue;
            ++enabledJobs;
            jobout<<j.id<<','<<j.src<<','<<j.dst<<','<<j.release<<','<<j.deadline<<','<<j.bytes<<','
                <<j.priority<<','<<j.delivered<<','<<j.acked<<','<<j.receivedAt<<','<<j.ackedAt<<','<<ProtocolVersion()<<'\n';
        }
        int changes=0,holds=0,deficit=0,active=0,rescueAck=0;
        int64_t goUptime=0;
        for(const auto& x:r){changes+=x.changes;holds+=x.hold;
            deficit+=x.deficit;rescueAck+=x.rescueAck;
            const auto uptime=x.goUptime+(x.role==1?Now()-x.roleSince:0);
            goUptime+=uptime;
            robotout<<x.id<<','<<x.deficit<<','<<x.changes<<','<<x.hold<<','<<x.rescueAck
                <<','<<uptime<<','<<x.role<<','<<ProtocolVersion()<<'\n';
            if(x.role==1)++active;}
        jobout.flush();
        summary<<"policy,scenario,n,seconds,seed,jobs,offered_bytes,timely_bytes,acked_bytes,timely_jobs,role_changes,holds,verified_moves,promoter_blackout_ms,client_outage_ms,unserved_ms,partition_ms,control_tx,control_bytes,control_airtime_us,active_go,go_uptime_ms,service_deficit,rescue_after_hold_ack,miss_wait,miss_blackout,miss_path,unsafe_state,overlap,false_success,permits,protocol_version\n";
        summary<<policy<<','<<scenario<<','<<n<<','<<seconds<<','<<seed<<','<<enabledJobs<<','<<totals.offered<<','
            <<totals.timely<<','<<totals.acked<<','<<totals.complete<<','<<changes<<','<<holds<<','<<verified<<','
            <<promoterBlackout<<','<<clientOutage<<','<<unservedMs<<','<<partitionMs<<','
            <<controlTx<<','<<controlBytes<<','<<(controlBytes*8.0/6.0)<<','<<active<<','
            <<goUptime<<','<<deficit<<','<<rescueAck<<','<<totals.missWait<<','
            <<totals.missBlackout<<','<<totals.missPath<<','<<unsafe<<','<<overlap<<','<<falseSuccess<<','<<permits<<','<<ProtocolVersion()<<'\n';
    }
