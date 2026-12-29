// Internal component of the single integrated Engine.
    void ReceiveDemand(int go,const std::vector<std::string>& p) {
        const bool v2=phaseB&&p.size()==10&&p[0]=="D2";
        if((!v2&&p.size()!=8)||r[go].role!=1)return;
        const int jid=std::stoi(p[1]),src=std::stoi(p[2]);
        if(src<0||src>=n||!r[go].roster.count(src)||std::stoi(p[7])!=r[go].epoch)return;
        if(v2) {
            const int64_t seq=std::stoll(p[8]),ttl=std::stoll(p[9]);
            if(ttl<=0||ttl>10000||r[go].seenDemandSeq[src]>=seq)return;
            r[go].seenDemandSeq[src]=seq;
        }
        const bool newJob=!r[go].peer.demand.count(jid);
        if(newJob)++r[go].newDemandBySource[src];
        r[go].peer.demand[jid]={src,std::stoi(p[3]),std::stoi(p[4]),std::stoi(p[5]),
            std::stoll(p[6]),Now(),r[go].epoch};
        if(v2)r[go].peer.demand[jid].ttlMs=std::stoll(p[9]);
        Log("DEMAND_RECEIVED",go,src,"job="+p[1]+";source=radio_or_local");
        if(phaseC&&(onlineJobIntervalMs>0||u2Candidates)&&newJob)
            Simulator::Schedule(MilliSeconds(100),&Engine::DecideOnDemand,this,go);
    }
    bool Fresh(const Robot& go,int i)const {
        auto it=go.peer.status.find(i);return it!=go.peer.status.end()&&Now()-it->second.seen<=1300&&
            it->second.epoch==go.epoch;
    }
