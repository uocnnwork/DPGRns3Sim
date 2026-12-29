// U5: an image proxy is carried by one Client. All image packets traverse
// GO--Client links inside their current group; GO--GO is only SD control.
    std::string U5Payload(int id,int fragment,int length)const {
        std::string value(length,'a');
        for(int k=0;k<length;++k)value[k]=static_cast<char>(
            'a'+((id*17+fragment*13+k*7)%26));
        return value;
    }
    std::string U5Digest(int id,int src,int dst,int bytes)const {
        uint64_t h=14695981039346656037ULL;
        const std::string header=std::to_string(id)+":"+std::to_string(src)+":"+
            std::to_string(dst)+":"+std::to_string(bytes)+":";
        for(unsigned char c:header){h^=c;h*=1099511628211ULL;}
        const int count=(bytes+999)/1000;
        for(int f=0;f<count;++f)
            for(unsigned char c:U5Payload(id,f,std::min(1000,bytes-f*1000))) {
                h^=c;h*=1099511628211ULL;
            }
        std::ostringstream out;out<<std::hex<<h;return out.str();
    }
    std::string U5Header(const U5Blob& b,int frag)const {
        return std::to_string(b.txn)+"|"+std::to_string(b.id)+"|"+
            std::to_string(b.src)+"|"+std::to_string(b.dst)+"|"+
            std::to_string(b.relay)+"|"+std::to_string(b.oldGo)+"|"+
            std::to_string(b.newGo)+"|"+std::to_string(b.bytes)+"|"+
            std::to_string(b.deadline)+"|"+b.digest+"|"+
            std::to_string(frag)+"|"+
            U5Payload(b.id,frag,std::min(1000,b.bytes-frag*1000));
    }
    bool U5Matches(const U5Blob& b,const std::vector<std::string>& p)const {
        return p.size()==13&&b.txn==std::stoi(p[1])&&b.id==std::stoi(p[2])&&
            b.src==std::stoi(p[3])&&b.dst==std::stoi(p[4])&&
            b.relay==std::stoi(p[5])&&b.oldGo==std::stoi(p[6])&&
            b.newGo==std::stoi(p[7])&&b.bytes==std::stoi(p[8])&&
            b.deadline==std::stoll(p[9])&&b.digest==p[10];
    }
    bool U5ValidFragment(const U5Blob& b,const std::vector<std::string>& p)const {
        if(!U5Matches(b,p)||b.bytes<1||b.bytes>u2RelayBufferBytes||
           b.digest!=U5Digest(b.id,b.src,b.dst,b.bytes)||Now()>=b.deadline)
            return false;
        const int frag=std::stoi(p[11]),count=(b.bytes+999)/1000;
        return frag>=0&&frag<count&&p[12]==
            U5Payload(b.id,frag,std::min(1000,b.bytes-frag*1000));
    }
    U5Blob U5FromPacket(const std::vector<std::string>& p)const {
        U5Blob b;b.txn=std::stoi(p[1]);b.id=std::stoi(p[2]);
        b.src=std::stoi(p[3]);b.dst=std::stoi(p[4]);
        b.relay=std::stoi(p[5]);b.oldGo=std::stoi(p[6]);
        b.newGo=std::stoi(p[7]);b.bytes=std::stoi(p[8]);
        b.deadline=std::stoll(p[9]);b.digest=p[10];return b;
    }
    void U5StartCustody(int oldGo) {
        auto& a=r[oldGo];const auto& m=a.u4Move;
        if(!m.active||m.caseId!=4||m.mover==oldGo||
           !a.roster.count(m.mover)||r[m.mover].role!=0||
           r[m.mover].go!=oldGo||!a.u2Offer.active||
           a.u2Offer.demandId!=m.demandId)return;
        const auto& o=a.u2Offer;
        if(o.src!=oldGo&&!a.roster.count(o.src))return;
        const auto demand=a.peer.demand.find(m.demandId);
        if(demand==a.peer.demand.end()||demand->second.deadline<=Now()||
           demand->second.bytes>u2RelayBufferBytes)return;
        U5Blob b;b.id=m.demandId;b.txn=m.txn;b.src=o.src;b.dst=o.dst;
        b.relay=m.mover;b.oldGo=oldGo;b.newGo=m.newGo;
        b.bytes=demand->second.bytes;b.deadline=demand->second.deadline;
        b.digest=U5Digest(b.id,b.src,b.dst,b.bytes);
        a.u5Blobs[b.id]=b;
        Log("U5_CUSTODY_START",oldGo,b.relay,"demand="+
            std::to_string(b.id)+";txn="+std::to_string(b.txn)+
            ";bytes="+std::to_string(b.bytes)+";digest="+b.digest);
        if(b.src==oldGo)U5SendCustody(b.src,b.id);
        else Send(oldGo,b.src,"C5S|"+U5Header(b,0).substr(0,
            U5Header(b,0).rfind('|')));
    }
    void U5SendCustody(int source,int id) {
        auto it=r[source].u5Blobs.find(id);
        if(it==r[source].u5Blobs.end())return;
        const U5Blob b=it->second;
        const int count=(b.bytes+999)/1000;
        for(int frag=0;frag<count;++frag) {
            const int64_t offset=u5CustodyExtraDelayMs+
                static_cast<int64_t>(std::ceil(frag*8000.0/dataGoodputKbps));
            Simulator::Schedule(MilliSeconds(offset),[this,source,b,frag]() {
                if(Now()>=b.deadline||r[source].radioDown||
                   r[source].u5Blobs.count(b.id)==0)return;
                const auto& q=r[source];
                if(source!=b.oldGo&&(q.role!=0||q.go!=b.oldGo))return;
                const std::string wire=U5Header(b,frag);
                if(source==b.oldGo)Send(source,b.relay,"C5F|"+wire,true);
                else Send(source,b.oldGo,"C5U|"+wire,true);
            });
        }
    }
    void U5StartDelivery(int relay) {
        auto& x=r[relay];if(x.role!=0||x.go<0)return;
        for(auto& [id,b]:x.u5Blobs) {
            if(!b.custodyAcked||b.deliveryStarted||b.newGo!=x.go||
               Now()>=b.deadline)continue;
            b.deliveryStarted=true;
            Log("U5_DELIVERY_START",relay,b.dst,"demand="+
                std::to_string(id)+";txn="+std::to_string(b.txn));
            const int count=(b.bytes+999)/1000;
            for(int frag=0;frag<count;++frag) {
                const int64_t offset=static_cast<int64_t>(
                    std::ceil(frag*8000.0/dataGoodputKbps));
                Simulator::Schedule(MilliSeconds(offset),[this,relay,id,frag]() {
                    auto it=r[relay].u5Blobs.find(id);
                    if(it==r[relay].u5Blobs.end())return;
                    const auto& q=it->second;
                    if(q.appAcked||Now()>=q.deadline||r[relay].role!=0||
                       r[relay].go!=q.newGo)return;
                    Send(relay,q.newGo,"C5D|"+U5Header(q,frag),true);
                });
            }
        }
    }
    void U5ReceiveTarget(int at,int sender,const std::vector<std::string>& p) {
        if(p.size()!=13||at!=std::stoi(p[4])||Now()>=std::stoll(p[9]))return;
        auto& dst=r[at];const U5Blob incoming=U5FromPacket(p);
        auto it=dst.u5Blobs.find(incoming.id);
        if(it==dst.u5Blobs.end())it=dst.u5Blobs.emplace(incoming.id,incoming).first;
        auto& b=it->second;
        if(!U5ValidFragment(b,p)||b.appAcked)return;
        const int frag=std::stoi(p[11]);b.fragments.insert(frag);
        if(b.fragments.size()!=static_cast<size_t>((b.bytes+999)/1000))return;
        b.appAcked=true;
        if(at==b.newGo)U6ImageDone(at,b.id);
        Log("U5_DEST_COMPLETE",at,b.relay,"demand="+
            std::to_string(b.id)+";txn="+std::to_string(b.txn)+
            ";bytes="+std::to_string(b.bytes)+
            ";digest="+b.digest);
        // Measurement truth is updated only by the destination application.
        if(b.id>=0&&b.id<static_cast<int>(jobs.size())) {
            auto& j=jobs[b.id];
            if(j.src==b.src&&j.dst==at&&j.bytes==b.bytes&&j.receivedAt<0) {
                j.receivedAt=Now();j.delivered=Now()<=j.deadline;
                if(!omitSourceImageAck) {
                    j.acked=true;j.ackedAt=Now();
                    Log("APP_ACK",at,b.relay,"job="+std::to_string(b.id)+
                        ";txn="+std::to_string(b.txn)+
                        ";via=relay;source="+std::to_string(b.src));
                }
            }
        }
        const std::string ack="C5K|"+std::to_string(b.txn)+"|"+
            std::to_string(b.id)+"|"+std::to_string(b.relay)+"|"+b.digest;
        if(at==b.newGo) {
            if(!omitSourceImageAck)Send(at,b.relay,"C5R|"+ack.substr(4),true);
        }
        else Send(at,b.newGo,ack,true);
    }
    bool HandleU5Control(int at,int sender,const std::vector<std::string>& p) {
        if(p.empty()||p[0]!="C5S")return false;
        try {
            if(p.size()!=12)return true;
            U5Blob b=U5FromPacket(p);
            auto& x=r[at];
            if(sender!=b.oldGo||at!=b.src||x.role!=0||x.go!=sender||
               b.bytes<1||b.bytes>u2RelayBufferBytes||
               b.deadline<=Now()||b.digest!=U5Digest(b.id,b.src,b.dst,b.bytes)||
               !x.releasedIntent.count(b.id)||
               x.releasedIntent[b.id].dst!=b.dst||
               x.releasedIntent[b.id].bytes!=b.bytes)return true;
            x.u5Blobs[b.id]=b;U5SendCustody(at,b.id);
        } catch(const std::exception&) {Log("U5_CONTROL_REJECT",at,sender);}
        return true;
    }
    bool HandleU5Data(int at,int sender,const std::vector<std::string>& p) {
        if(p.empty()||p[0].rfind("C5",0)!=0)return false;
        try {
            auto& x=r[at];
            if(p[0]=="C5U"&&p.size()==13) {
                const int id=std::stoi(p[2]);
                auto it=x.u5Blobs.find(id);
                if(it!=x.u5Blobs.end()&&x.role==1&&sender==it->second.src&&
                   x.roster.count(sender)&&U5ValidFragment(it->second,p))
                    Send(at,it->second.relay,"C5F|"+
                        U5Header(it->second,std::stoi(p[11])),true);
            } else if(p[0]=="C5F"&&p.size()==13) {
                const U5Blob incoming=U5FromPacket(p);
                if(at!=incoming.relay||sender!=incoming.oldGo||x.role!=0||
                   x.go!=sender||incoming.bytes>u2RelayBufferBytes)return true;
                auto it=x.u5Blobs.find(incoming.id);
                if(it==x.u5Blobs.end()) {
                    int occupied=0;
                    for(const auto& [otherId,other]:x.u5Blobs)
                        if(otherId!=incoming.id&&other.relay==at&&
                           !other.appAcked&&other.deadline>Now())
                            occupied+=other.bytes;
                    if(occupied+incoming.bytes>u2RelayBufferBytes) {
                        Log("U5_BUFFER_FULL",at,sender,"demand="+
                            std::to_string(incoming.id));return true;
                    }
                }
                if(it==x.u5Blobs.end())
                    it=x.u5Blobs.emplace(incoming.id,incoming).first;
                else if(incoming.txn>it->second.txn&&
                        incoming.oldGo==it->second.oldGo&&
                        incoming.src==it->second.src&&
                        incoming.dst==it->second.dst)
                    it->second=incoming; // New lease replaces an incomplete copy.
                auto& b=it->second;
                if(!U5ValidFragment(b,p)||b.custodyAcked)return true;
                b.fragments.insert(std::stoi(p[11]));
                if(b.fragments.size()==static_cast<size_t>((b.bytes+999)/1000)) {
                    b.custodyAcked=true;
                    Log("U5_CUSTODY_COMPLETE",at,b.oldGo,"demand="+
                        std::to_string(b.id)+";txn="+std::to_string(b.txn)+
                        ";bytes="+std::to_string(b.bytes)+
                        ";digest="+b.digest);
                    Send(at,b.oldGo,"C5A|"+std::to_string(b.txn)+"|"+
                        std::to_string(b.id)+"|"+std::to_string(b.bytes)+"|"+
                        b.digest,true);
                }
            } else if(p[0]=="C5A"&&p.size()==5) {
                const int txn=std::stoi(p[1]),id=std::stoi(p[2]);
                auto it=x.u5Blobs.find(id);
                if(x.role!=1||it==x.u5Blobs.end()||sender!=it->second.relay||
                   !x.roster.count(sender)||txn!=it->second.txn||
                   std::stoi(p[3])!=it->second.bytes||p[4]!=it->second.digest||
                   Now()>=it->second.deadline)return true;
                it->second.custodyAcked=true;
                Log("U5_CUSTODY_ACK",at,sender,"demand="+
                    std::to_string(id)+";txn="+std::to_string(txn));
                if(it->second.src==at)x.u5Delegated[id]=txn;
                else Send(at,it->second.src,"C5C|"+std::to_string(txn)+"|"+
                    std::to_string(id),true);
                U4CustodyConfirmed(at,id,sender,txn);
            } else if(p[0]=="C5C"&&p.size()==3) {
                const int txn=std::stoi(p[1]),id=std::stoi(p[2]);
                auto it=x.u5Blobs.find(id);
                if(it!=x.u5Blobs.end()&&sender==it->second.oldGo&&
                   txn==it->second.txn&&x.role==0&&x.go==sender)
                    x.u5Delegated[id]=txn;
            } else if(p[0]=="C5D"&&p.size()==13) {
                const U5Blob b=U5FromPacket(p);
                if(x.role!=1||at!=b.newGo||sender!=b.relay||
                   !x.roster.count(sender)||!x.roster.count(b.dst)||
                   !U5ValidFragment(b,p))return true;
                U6ImageProgress(at,b.id,b.bytes,b.deadline);
                if(b.dst==at)U5ReceiveTarget(at,sender,p);
                else Send(at,b.dst,"C5T|"+U5Header(b,std::stoi(p[11])),true);
            } else if(p[0]=="C5T"&&p.size()==13) {
                if(x.role==0&&x.go==sender&&sender==std::stoi(p[7]))
                    U5ReceiveTarget(at,sender,p);
            } else if(p[0]=="C5K"&&p.size()==5) {
                const int relay=std::stoi(p[3]);
                if(x.role==1&&x.roster.count(sender)&&x.roster.count(relay)) {
                    U6ImageDone(at,std::stoi(p[2]));
                    if(!omitSourceImageAck)
                        Send(at,relay,"C5R|"+p[1]+"|"+p[2]+"|"+p[3]+"|"+p[4],true);
                }
            } else if(p[0]=="C5R"&&p.size()==5) {
                const int id=std::stoi(p[2]);auto it=x.u5Blobs.find(id);
                if(x.role==0&&x.go==sender&&it!=x.u5Blobs.end()&&
                   it->second.newGo==sender&&it->second.txn==std::stoi(p[1])&&
                   it->second.relay==at&&p[4]==it->second.digest) {
                    it->second.appAcked=true;
                    Log("U5_RELAY_APP_ACK_RX",at,sender,"demand="+
                        std::to_string(id));
                }
            }
        } catch(const std::exception&) {Log("U5_DATA_REJECT",at,sender);}
        return true;
    }
