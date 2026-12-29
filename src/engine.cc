#include "scheduler_v2.h"
#include "model.h"
#include "decision_policy.h"
#include "u2_candidate_policy.h"
#include "transaction_guard.h"
#include "trace_loader.h"
#include "metrics.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/mobility-module.h"
#include "ns3/network-module.h"
#include "ns3/wifi-module.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace ns3;
namespace {
std::vector<std::string> Split(const std::string& s,char sep='|') {
    std::vector<std::string> out;std::stringstream in(s);std::string x;
    while(std::getline(in,x,sep))out.push_back(x);
    return out;
}
std::string Body(Ptr<Packet> p) {
    std::string s(p->GetSize(),'\0');p->CopyData(reinterpret_cast<uint8_t*>(s.data()),s.size());
    auto end=s.find('#');if(end!=std::string::npos)s.resize(end);return s;
}
class Engine {
public:
    std::string input,output,policy="B0",scenario="local_pairs";
    int n=5,seconds=300,seed=1,formationMs=700,joinMs=700,maxWaitMs=500,
        clockGuardMs=100,
        horizonMs=5000,dwellMs=15000,failurePct=0,onlineJobIntervalMs=0;
    double forecastErrorM=0,radioRangeM=22.0;
    bool threePiDirect=false;
    // Experimental Pi pilot path: one admission SD exchange and an early local
    // detach only while no intra-group flow involving the mover is active.
    bool minimalIdleMove=false;
    bool u1Snapshot=false;
    bool u2Candidates=false;
    bool u3Transfer=false,dropU3ResponseOnce=false,u3ResponseDropped=false,
        duplicateU3RequestOnce=false,u3RequestDuplicated=false,
        denyU3TargetOnce=false,u3TargetDenied=false;
    bool u4Execute=false;
    bool u5Relay=false,dropU5CustodyFragmentOnce=false,
        u5CustodyFragmentDropped=false,dropU5CustodyAckOnce=false,
        u5CustodyAckDropped=false;
    int u5CustodyExtraDelayMs=0;
    bool u6Arbiter=false;
    bool omitSourceImageAck=false;
    bool u8AllowDstMove=true,u8AllowCarryRelay=true;
    int u6CoverageHysteresisMs=3000,u6CoverageDwellMs=8000,
        u6SdBudget=4,u6SdWindowMs=60000,u6MaxOpenSd=1;
    int u3ResponseExtraDelayMs=0;
    bool dropSnapshotPartOnce=false,snapshotPartDropped=false;
    std::string snapshotRunId="run";
    int snapshotPeriodMs=2500,snapshotTtlMs=16000;
    int u2RelayBufferBytes=65536;
    std::string sdRunSamplesPct="";
    int sdEffectiveSuccessPct=90;
    int sdOneWayMs=4000,sdSuccessPct=90,onlineBlobBytes=51200,
        onlineJobDeadlineMs=180000;
    int joinMinMs=4500,joinP10Ms=5121,joinMedianMs=19502,joinP90Ms=39647;
    double dataGoodputKbps=37.581429;
    std::mt19937 calibrationRng;
    int SampleJoinMs() {
        if(!threePiDirect)return joinMs;
        // Piecewise C3 training quantiles of detach-to-link, never holdout.
        const double u=std::generate_canonical<double,32>(calibrationRng);
        if(u<0.1)return static_cast<int>(joinMinMs+(joinP10Ms-joinMinMs)*u/0.1);
        if(u<0.5)return static_cast<int>(joinP10Ms+(joinMedianMs-joinP10Ms)*(u-0.1)/0.4);
        if(u<0.9)return static_cast<int>(joinMedianMs+(joinP90Ms-joinMedianMs)*(u-0.5)/0.4);
        return static_cast<int>(joinP90Ms+(joinMs-joinP90Ms)*(u-0.9)/0.1);
    }
    bool dropPrepareAckOnce=false,dropCommitAckOnce=false,dropJoinAckOnce=false,
        dropAppVerify=false;
    bool enableReplace=false;
    bool phaseB=false,phaseC=false,eventAudit=false,ablateDemand=false,ablateRole=false,
        n4Workload=false,demandOnly=false,fixedCluster=false,
        relayControl=true,relayData=true,onlineGoals=false,
        onlineData=false,dropStatus=false;
    int disabledSource=-1,relayHopLimit=5,queueLimit=32;
    int probeControlFrom=-1,probeControlTo=-1,probeControlAtMs=6000;
    int probeControlAgainAtMs=-1,failRelayGo=-1,failRelayAtMs=9000,
        restoreRelayAtMs=-1;
    int probeDirectFrom=-1,probeDirectTo=-1,probeDirectAtMs=6000;
    int bumpEpochGo=-1,bumpEpochAtMs=7000,injectStaleControlAtMs=-1;
    int injectPinProbeAtMs=-1;
    int probeFloodCount=0;
    double acceleration=1.2;
    bool injectConflict=false;
    bool injectStalePrepare=false,injectLateAck=false,injectLeaderLoss=false;
    bool denyAdmission=false,dropPromotedHello=false,noCapability=false,noPin=false,
        staleCandidateStatus=false;
    bool revokeTargetAfterAdmissionOnce=false,targetCapacityRevoked=false;
    int demoteDwellUntilMs=0,demoteCooldownUntilMs=0;
    int forceDemoteGo=-1,forceDemoteTarget=-1,forceDemoteAtMs=5500,
        forceDemoteRetryAtMs=-1;
    int failJoinClient=-1,failIpClient=-1,denyAdmissionClient=-1;
    int rebootGo=-1,rebootAtMs=9000,rebootDurationMs=2500;
    std::string reorderControlType="";
    int reorderControlDelayMs=350;
    bool reorderApplied=false;
    void Run() {
        NS_ABORT_MSG_IF(phaseC&&!phaseB,"phaseC requires phaseB packet model");
        NS_ABORT_MSG_IF(!std::isfinite(radioRangeM)||radioRangeM<=0,
                        "radioRangeM must be finite and positive");
        NS_ABORT_MSG_IF(onlineJobIntervalMs<0,
                        "onlineJobIntervalMs must be nonnegative");
        NS_ABORT_MSG_IF(minimalIdleMove&&(!phaseB||!phaseC),
                        "minimalIdleMove requires phaseB=1 phaseC=1");
        NS_ABORT_MSG_IF(u1Snapshot&&(!threePiDirect||!phaseC||
                        snapshotPeriodMs<500||snapshotTtlMs<=sdOneWayMs+snapshotPeriodMs||
                        snapshotRunId.empty()||snapshotRunId.size()>32||
                        snapshotRunId.find_first_not_of(
                            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")
                            !=std::string::npos),
                        "U1 snapshot needs direct Pi profile, valid run ID and TTL");
        NS_ABORT_MSG_IF(u2Candidates&&(!u1Snapshot||!minimalIdleMove||
                        u2RelayBufferBytes<1),
                        "U2 candidates require U1, minimal idle and relay buffer");
        NS_ABORT_MSG_IF(u3Transfer&&(!u2Candidates||u3ResponseExtraDelayMs<0),
                        "U3 transfer requires U2 and nonnegative response delay");
        NS_ABORT_MSG_IF(u4Execute&&!u3Transfer,"U4 requires U3 transfer");
        NS_ABORT_MSG_IF(u5Relay&&!u4Execute,"U5 requires U4 execution");
        NS_ABORT_MSG_IF(u6Arbiter&&(!u5Relay||u6CoverageHysteresisMs<0||
            u6CoverageDwellMs<0||u6SdBudget<1||u6SdWindowMs<1000||
            u6MaxOpenSd<1),"U6 requires U5 and valid arbitration limits");
        NS_ABORT_MSG_IF(omitSourceImageAck&&(!u6Arbiter||!threePiDirect),
                        "omitSourceImageAck requires U6 and threePiDirect");
        NS_ABORT_MSG_IF((n4Workload||demandOnly||fixedCluster)&&
                        (!phaseB||!phaseC||!minimalIdleMove),
                        "N4 modes require phaseB=1 phaseC=1 minimalIdleMove=1");
        NS_ABORT_MSG_IF(demandOnly&&fixedCluster,
                        "demandOnly and fixedCluster are mutually exclusive");
        if(threePiDirect) {
            NS_ABORT_MSG_IF(!phaseB||!phaseC||relayControl||relayData,
                "threePiDirect requires phaseB=1 phaseC=1 relayControl=0 relayData=0");
            NS_ABORT_MSG_IF(sdOneWayMs<0||sdSuccessPct<0||sdSuccessPct>100||
                onlineBlobBytes<1||onlineJobDeadlineMs<1||dataGoodputKbps<=0,
                "invalid three-Pi primitive profile");
            NS_ABORT_MSG_IF(joinMinMs<1||joinMinMs>joinP10Ms||
                joinP10Ms>joinMedianMs||joinMedianMs>joinP90Ms||joinP90Ms>joinMs,
                "invalid three-Pi join quantiles");
            calibrationRng.seed(static_cast<uint32_t>(seed)*314159u+2718u);
            sdEffectiveSuccessPct=sdSuccessPct;
            if(!sdRunSamplesPct.empty()) {
                std::vector<int> samples;
                std::stringstream values(sdRunSamplesPct);
                std::string value;
                while(std::getline(values,value,',')) {
                    NS_ABORT_MSG_IF(value.empty()||value.find_first_not_of("0123456789")!=std::string::npos,
                                    "invalid sdRunSamplesPct entry");
                    const int rate=std::stoi(value);
                    NS_ABORT_MSG_IF(rate<0||rate>100,"invalid sdRunSamplesPct rate");
                    samples.push_back(rate);
                }
                NS_ABORT_MSG_IF(samples.empty(),"empty sdRunSamplesPct list");
                sdEffectiveSuccessPct=samples[calibrationRng()%samples.size()];
            }
        }
        Load();Setup();
        Log("PROTOCOL_VERSION",-1,-1,ProtocolVersion());
        if(threePiDirect)Log("SD_RUN_PROFILE",-1,-1,
                              "success_pct="+std::to_string(sdEffectiveSuccessPct));
        if(forceDemoteGo>=0&&forceDemoteGo<n) {
            r[forceDemoteGo].readyAt=demoteDwellUntilMs;
            r[forceDemoteGo].cooldownUntil=demoteCooldownUntilMs;
        }
        for(int i=0;i<n;i++) {
            Simulator::Schedule(MilliSeconds(150+i*7),&Engine::Hello,this,i);
            r[i].nextDataTickAt=400+i*11;
            Simulator::Schedule(MilliSeconds(400+i*11),&Engine::DataTick,this,i);
            if(r[i].role==1){r[i].decisionScheduled=true;
                Simulator::Schedule(MilliSeconds(phaseC&&
                    (onlineGoals||minimalIdleMove||n4Workload)?1000:5000),
                    &Engine::Decide,this,i);}
        }
        if(u1Snapshot)Simulator::Schedule(MilliSeconds(1000),
            &Engine::SnapshotTick,this);
        if(phaseB) {
            Simulator::Schedule(MilliSeconds(100),&Engine::MotionTick,this);
            for(int i=0;i<n;i++)
                Simulator::Schedule(MilliSeconds(300+i*9),&Engine::DataHello,this,i);
            if(onlineGoals)for(int i=0;i<n;i++)
                Simulator::Schedule(MilliSeconds(1000+i*139),&Engine::OnlineGoal,this,i);
            if(onlineData)for(int i=0;i<n;i++)if(i!=disabledSource) {
                const int64_t first=onlineJobIntervalMs>0?
                    1000+static_cast<int64_t>(dataRng[i]() %
                        static_cast<unsigned>(onlineJobIntervalMs)):
                    1500+i*223;
                if(first<seconds*1000)
                    Simulator::Schedule(MilliSeconds(first),&Engine::OnlineJob,this,i);
            }
            if(probeControlFrom>=0&&probeControlFrom<n&&probeControlTo>=0&&probeControlTo<n)
                Simulator::Schedule(MilliSeconds(probeControlAtMs),[this]() {
                    Send(probeControlFrom,probeControlTo,"PBR|"+
                        std::to_string(probeControlFrom)+"|"+
                        std::to_string(probeControlAtMs));
                    Log("CONTROL_PROBE_SENT",probeControlFrom,probeControlTo);
                });
            if(probeControlAgainAtMs>0&&probeControlFrom>=0&&probeControlFrom<n&&
               probeControlTo>=0&&probeControlTo<n)
                Simulator::Schedule(MilliSeconds(probeControlAgainAtMs),[this]() {
                    Send(probeControlFrom,probeControlTo,"PBR|"+
                        std::to_string(probeControlFrom)+"|"+
                        std::to_string(probeControlAgainAtMs));
                    Log("CONTROL_PROBE_SENT",probeControlFrom,probeControlTo,
                        "second=1");
                });
            if(failRelayGo>=0&&failRelayGo<n) {
                Simulator::Schedule(MilliSeconds(failRelayAtMs),[this]() {
                    r[failRelayGo].radioDown=true;
                    Log("RADIO_DOWN",failRelayGo);
                });
                if(restoreRelayAtMs>failRelayAtMs)
                    Simulator::Schedule(MilliSeconds(restoreRelayAtMs),[this]() {
                        r[failRelayGo].radioDown=false;
                        Log("RADIO_UP",failRelayGo);
                    });
            }
            if(rebootGo>=0&&rebootGo<n&&rebootDurationMs>0) {
                Simulator::Schedule(MilliSeconds(rebootAtMs),[this]() {
                    auto& go=r[rebootGo];
                    if(go.role!=1)return;
                    const auto former=go.roster;
                    go.radioDown=true;
                    go.roster.clear();go.peer={};go.admission.clear();
                    go.admissionEpoch.clear();go.admissionSource.clear();
                    go.admissionProposal.clear();go.clientMoveEpoch.clear();
                    go.admissionToken.clear();go.moveReservationToken.clear();
                    go.localTransfers.clear();
                    go.rollbackPending.clear();go.routePins.clear();
                    go.dataRoutes.clear();go.dataLinkSeen.clear();
                    go.seenControl.clear();go.seenData.clear();
                    go.stage=0;go.target=-1;go.merging=false;
                    go.role=3;go.go=-1;
                    for(int member:former)if(member!=rebootGo) {
                        auto& client=r[member];
                        client.role=3;client.go=-1;client.stage=0;
                        client.target=-1;client.outageStart=Now();
                        client.recoveryOldGo=rebootGo;
                        client.recoveryTarget=-1;
                        client.orphanedAt=Now();
                        client.recoveryAttemptAt=-1;
                        Log("CLIENT_PARTITIONED_BY_GO_REBOOT",member,rebootGo);
                    }
                    Log("GO_REBOOT_DOWN",rebootGo,-1,
                        "former_roster="+std::to_string(former.size()));
                });
                Simulator::Schedule(MilliSeconds(rebootAtMs+rebootDurationMs),[this]() {
                    auto& go=r[rebootGo];
                    if(go.role!=3)return;
                    go.role=1;go.go=rebootGo;go.roster.insert(rebootGo);
                    go.goEpochCounter=std::max(go.goEpochCounter,go.epoch)+1;
                    go.epoch=go.goEpochCounter;go.radioDown=false;
                    go.roleSince=Now();go.readyAt=Now()+dwellMs;
                    Log("GO_REBOOT_UP",rebootGo,-1,
                        "epoch="+std::to_string(go.epoch));
                });
            }
            if(probeDirectFrom>=0&&probeDirectFrom<n&&probeDirectTo>=0&&probeDirectTo<n)
                Simulator::Schedule(MilliSeconds(probeDirectAtMs),[this]() {
                    Send(probeDirectFrom,probeDirectTo,"PBR|"+
                        std::to_string(probeDirectFrom)+"|"+
                        std::to_string(probeDirectAtMs));
                    Log("DIRECT_PROBE_ATTEMPT",probeDirectFrom,probeDirectTo);
                });
            if(bumpEpochGo>=0&&bumpEpochGo<n)
                Simulator::Schedule(MilliSeconds(bumpEpochAtMs),[this]() {
                    ++r[bumpEpochGo].epoch;
                    Log("GO_EPOCH_BUMP",bumpEpochGo,-1,
                        "epoch="+std::to_string(r[bumpEpochGo].epoch));
                });
            if(injectStaleControlAtMs>0&&probeControlFrom>=0&&probeControlTo>=0)
                Simulator::Schedule(MilliSeconds(injectStaleControlAtMs),[this]() {
                    auto& source=r[probeControlFrom];
                    const int msg=static_cast<int>(++source.controlSeq);
                    source.seenControl[probeControlFrom*1000000+msg]=Now();
                    Broadcast(probeControlFrom,"CF|"+std::to_string(probeControlFrom)+"|"+
                        std::to_string(probeControlTo)+"|"+std::to_string(msg)+"|"+
                        std::to_string(relayHopLimit)+"|"+std::to_string(source.epoch)+
                        "|1|PBR|"+std::to_string(probeControlFrom)+"|"+
                        std::to_string(injectStaleControlAtMs));
                    Log("STALE_CONTROL_INJECTED",probeControlFrom,probeControlTo);
                });
            if(injectPinProbeAtMs>0&&probeControlFrom>=0&&probeControlTo>=0)
                Simulator::Schedule(MilliSeconds(injectPinProbeAtMs),[this]() {
                    const int origin=probeControlFrom,target=probeControlTo;
                    Send(origin,target,"A|"+std::to_string(origin)+"|1|7777|"+
                        std::to_string(Now()+2000)+"|0|0");
                    Log("PIN_PROBE_SENT",origin,target);
                    Simulator::Schedule(MilliSeconds(500),[this,origin,target]() {
                        Send(target,origin,"VF|1|7777|1");
                        Log("PIN_RELEASE_PROBE_SENT",target,origin);
                    });
                });
            if(probeFloodCount>0&&probeControlFrom>=0&&probeControlTo>=0)
                Simulator::Schedule(MilliSeconds(probeControlAtMs),[this]() {
                    for(int k=0;k<probeFloodCount;k++)
                        Send(probeControlFrom,probeControlTo,"PBR|"+
                            std::to_string(probeControlFrom)+"|"+
                            std::to_string(probeControlAtMs+k+1));
                    Log("CONTROL_FLOOD_PROBE",probeControlFrom,probeControlTo,
                        "count="+std::to_string(probeFloodCount));
                });
        }
        Simulator::Schedule(Seconds(1),&Engine::Audit,this);
        if(injectConflict&&n>=5) {
            Simulator::Schedule(MilliSeconds(4500),[this]() {
                Send(0,2,"P|0|1|99|10500");
                Send(1,2,"P|1|1|77|10500");
            });
            Simulator::Schedule(MilliSeconds(4600),[this]() {
                Send(0,2,"P|0|1|100|10500");
            });
        }
        if(injectStalePrepare&&n>=3)
            Simulator::Schedule(MilliSeconds(4500),[this]() {
                Send(0,2,"P|0|0|88|10500");Log("STALE_PREPARE_SENT",0,2);
            });
        if(injectLateAck&&n>=3)
            Simulator::Schedule(MilliSeconds(9000),[this]() {
                Send(2,0,"PA|2|1");Send(2,0,"CA|2|1");
                Log("LATE_ACK_INJECTED",2,0,"proposal=1");
            });
        if(injectLeaderLoss&&n>=3)
            Simulator::Schedule(MilliSeconds(5700),[this]() {
                nodes.Get(0)->GetObject<MobilityModel>()->SetPosition(Vector(-40,0,0));
                Log("LEADER_LINK_LOSS",0,2);
            });
        if(forceDemoteGo>=0&&forceDemoteGo<n&&forceDemoteTarget>=0&&
           forceDemoteTarget<n) {
            Simulator::Schedule(MilliSeconds(forceDemoteAtMs),[this]() {
                r[forceDemoteGo].merging=true;
                RequestDemote(forceDemoteGo,forceDemoteTarget);
            });
            if(forceDemoteRetryAtMs>forceDemoteAtMs)
                Simulator::Schedule(MilliSeconds(forceDemoteRetryAtMs),[this]() {
                    r[forceDemoteGo].merging=true;
                    RequestDemote(forceDemoteGo,forceDemoteTarget);
                });
        }
        Simulator::Stop(Seconds(seconds));Simulator::Run();Finish();Simulator::Destroy();
    }
private:
    NodeContainer nodes;std::vector<Ipv4Address> ip;std::vector<Robot> r;std::vector<Job> jobs;
    std::ofstream event,summary,jobout,series,robotout;
    std::ofstream packetout,motionout,stateout,violationout;
    std::vector<std::mt19937> goalRng,dataRng;
    std::vector<int> lastQueueBytes;
    int64_t nextSnapshotOwnerAuditAt=0;
    std::map<std::string,int> pendingUnicast;
    int unsafe=0,overlap=0,falseSuccess=0,permits=0,verified=0,controlTx=0;
    bool prepareAckDropped=false,commitAckDropped=false,joinAckDropped=false;
    int64_t promoterBlackout=0,clientOutage=0,unservedMs=0,partitionMs=0,controlBytes=0;
#include "components/engine_core.inc"
#include "components/control_transport.inc"
#include "components/mobility_intent.inc"
#include "components/snapshot_sd.inc"
#include "components/u2_candidate_flow.inc"
#include "components/u3_transfer_sd.inc"
#include "components/u4_safe_move.inc"
#include "components/u5_relay_custody.inc"
#include "components/u6_arbiter.inc"
#include "components/phase_b.inc"
#include "components/control_cache.inc"
#include "components/membership_transaction.inc"
#include "components/control_dispatch.inc"
#include "components/data_plane.inc"
#include "components/metrics_output.inc"
};
}
int main(int argc,char** argv) {
    Engine e;CommandLine c(__FILE__);
    c.AddValue("input","input directory",e.input);c.AddValue("output","output prefix",e.output);
    c.AddValue("policy","B0..B5",e.policy);c.AddValue("scenario","scenario",e.scenario);
    c.AddValue("n","robots",e.n);c.AddValue("seconds","duration",e.seconds);
    c.AddValue("seed","seed",e.seed);c.AddValue("formationMs","formation delay",e.formationMs);
    c.AddValue("joinMs","join delay",e.joinMs);c.AddValue("maxWaitMs","max wait",e.maxWaitMs);
    c.AddValue("clockGuardMs","clock offset guard for selected slot",e.clockGuardMs);
    c.AddValue("horizonMs","forecast horizon",e.horizonMs);c.AddValue("dwellMs","minimum dwell",e.dwellMs);
    c.AddValue("failurePct","formation failure percent",e.failurePct);
    c.AddValue("forecastErrorM","forecast position error",e.forecastErrorM);
    c.AddValue("radioRangeM","shared radio/control/data range in metres",e.radioRangeM);
    c.AddValue("threePiDirect","enable Pi-only direct WFD application abstraction",e.threePiDirect);
    c.AddValue("minimalIdleMove","experimental one-SD early move when the client is locally idle",e.minimalIdleMove);
    c.AddValue("u1Snapshot","enable U1 GO snapshot exchange over modeled direct SD",e.u1Snapshot);
    c.AddValue("u2Candidates","enable U2 local candidate offer preparation",e.u2Candidates);
    c.AddValue("u3Transfer","enable U3 one-pair GO SD agreement",e.u3Transfer);
    c.AddValue("u4Execute","enable U4 guarded execution after U3 ACCEPT",e.u4Execute);
    c.AddValue("u5Relay","enable U5 packet custody and relay delivery",e.u5Relay);
    c.AddValue("u6Arbiter","enable U6 local coverage/transfer arbitration",e.u6Arbiter);
    c.AddValue("omitSourceImageAck","omit end-to-end application image ACK to the original sender",e.omitSourceImageAck);
    c.AddValue("u8AllowDstMove","U8 ablation: allow destination client to move",e.u8AllowDstMove);
    c.AddValue("u8AllowCarryRelay","U8 ablation: allow image-carrying relay",e.u8AllowCarryRelay);
    c.AddValue("u6CoverageHysteresisMs","stable coverage candidate interval",e.u6CoverageHysteresisMs);
    c.AddValue("u6CoverageDwellMs","minimum GO interval after coverage action",e.u6CoverageDwellMs);
    c.AddValue("u6SdBudget","transactional SD request budget per GO and window",e.u6SdBudget);
    c.AddValue("u6SdWindowMs","rolling transactional SD budget window",e.u6SdWindowMs);
    c.AddValue("u6MaxOpenSd","maximum open inbound SD reservations per GO",e.u6MaxOpenSd);
    c.AddValue("dropU5CustodyFragmentOnce","test: lose one custody data fragment",e.dropU5CustodyFragmentOnce);
    c.AddValue("dropU5CustodyAckOnce","test: lose relay custody ACK",e.dropU5CustodyAckOnce);
    c.AddValue("u5CustodyExtraDelayMs","test: delay custody data stream",e.u5CustodyExtraDelayMs);
    c.AddValue("dropU3ResponseOnce","test: drop one U3 SD response",e.dropU3ResponseOnce);
    c.AddValue("duplicateU3RequestOnce","test: duplicate one U3 request",e.duplicateU3RequestOnce);
    c.AddValue("denyU3TargetOnce","test: deny one U3 request at target",e.denyU3TargetOnce);
    c.AddValue("u3ResponseExtraDelayMs","test: extra SD response delay",e.u3ResponseExtraDelayMs);
    c.AddValue("u2RelayBufferBytes","U2 assumed per-relay image buffer size",e.u2RelayBufferBytes);
    c.AddValue("dropSnapshotPartOnce","test: drop the first nonzero snapshot fragment",e.dropSnapshotPartOnce);
    c.AddValue("snapshotRunId","U1 run identifier on snapshot wire",e.snapshotRunId);
    c.AddValue("snapshotPeriodMs","U1 periodic snapshot interval",e.snapshotPeriodMs);
    c.AddValue("snapshotTtlMs","U1 snapshot lease in milliseconds",e.snapshotTtlMs);
    c.AddValue("sdOneWayMs","modeled one-way GO SD service delay",e.sdOneWayMs);
    c.AddValue("sdSuccessPct","GO SD message completion probability percent",e.sdSuccessPct);
    c.AddValue("sdRunSamplesPct","comma-separated run-level GO SD completion rates; empty uses sdSuccessPct",e.sdRunSamplesPct);
    c.AddValue("onlineBlobBytes","online job payload bytes in three-Pi profile",e.onlineBlobBytes);
    c.AddValue("onlineJobDeadlineMs","online job deadline after release",e.onlineJobDeadlineMs);
    c.AddValue("dataGoodputKbps","application-level Pi blob service rate",e.dataGoodputKbps);
    c.AddValue("joinMinMs","minimum sampled Pi join delay",e.joinMinMs);
    c.AddValue("joinP10Ms","Pi join p10",e.joinP10Ms);
    c.AddValue("joinMedianMs","Pi join median",e.joinMedianMs);
    c.AddValue("joinP90Ms","Pi join p90",e.joinP90Ms);
    c.AddValue("dropPrepareAckOnce","drop first promotion PREPARE ACK",e.dropPrepareAckOnce);
    c.AddValue("dropCommitAckOnce","drop first promotion COMMIT ACK",e.dropCommitAckOnce);
    c.AddValue("failJoinClient","inject target join failure for client ID",e.failJoinClient);
    c.AddValue("failIpClient","test: association accepted but IP readiness fails for client ID",e.failIpClient);
    c.AddValue("denyAdmissionClient","test: deny admission only for this client ID",e.denyAdmissionClient);
    c.AddValue("rebootGo","fault: GO process loses group/cache state",e.rebootGo);
    c.AddValue("rebootAtMs","fault: GO reboot start",e.rebootAtMs);
    c.AddValue("rebootDurationMs","fault: GO restart delay",e.rebootDurationMs);
    c.AddValue("reorderControlType","fault: delay first control packet of this type",e.reorderControlType);
    c.AddValue("reorderControlDelayMs","fault: first packet delay",e.reorderControlDelayMs);
    c.AddValue("dropJoinAckOnce","drop first target join ACK",e.dropJoinAckOnce);
    c.AddValue("dropAppVerify","test: suppress application PING/PONG after JOIN",e.dropAppVerify);
    c.AddValue("enableReplace","enable R3-style full replacement in integrated engine",e.enableReplace);
    c.AddValue("phaseB","enable packet mesh and distributed goal/data workload",e.phaseB);
    c.AddValue("phaseC","enable adaptive role selection and transactions",e.phaseC);
    c.AddValue("eventAudit","check membership after every logged event",e.eventAudit);
    c.AddValue("n4Workload","N4 exogenous per-robot waypoint/job streams",e.n4Workload);
    c.AddValue("demandOnly","N4 ablation: only demand-driven decisions and recovery",e.demandOnly);
    c.AddValue("fixedCluster","N4 baseline: no voluntary membership or role transactions",e.fixedCluster);
    c.AddValue("ablateDemand","ignore received demand during decisions and slot choice",e.ablateDemand);
    c.AddValue("ablateRole","disallow promotion and GO demotion in adaptive decisions",e.ablateRole);
    c.AddValue("relayControl","allow GO multi-hop control",e.relayControl);
    c.AddValue("relayData","allow GO multi-hop data",e.relayData);
    c.AddValue("onlineGoals","generate each robot's goals on local clock",e.onlineGoals);
    c.AddValue("onlineData","generate each robot's jobs on local clock",e.onlineData);
    c.AddValue("onlineJobIntervalMs","mean per-robot interval for sparse online jobs; 0 keeps legacy profiles",e.onlineJobIntervalMs);
    c.AddValue("dropStatus","fault: suppress client STATUS",e.dropStatus);
    c.AddValue("disabledSource","suppress one robot's generated/offered jobs",e.disabledSource);
    c.AddValue("relayHopLimit","GO mesh hop limit",e.relayHopLimit);
    c.AddValue("queueLimit","maximum queued GO packets",e.queueLimit);
    c.AddValue("acceleration","robot acceleration limit m/s2",e.acceleration);
    c.AddValue("probeControlFrom","GO probe source",e.probeControlFrom);
    c.AddValue("probeControlTo","GO probe target",e.probeControlTo);
    c.AddValue("probeControlAtMs","GO probe start",e.probeControlAtMs);
    c.AddValue("probeControlAgainAtMs","second GO probe start",e.probeControlAgainAtMs);
    c.AddValue("failRelayGo","GO radio to suppress",e.failRelayGo);
    c.AddValue("failRelayAtMs","radio suppression time",e.failRelayAtMs);
    c.AddValue("restoreRelayAtMs","radio restoration time",e.restoreRelayAtMs);
    c.AddValue("probeDirectFrom","test direct packet source",e.probeDirectFrom);
    c.AddValue("probeDirectTo","test direct packet target",e.probeDirectTo);
    c.AddValue("probeDirectAtMs","direct probe start",e.probeDirectAtMs);
    c.AddValue("bumpEpochGo","test GO epoch change",e.bumpEpochGo);
    c.AddValue("bumpEpochAtMs","GO epoch change time",e.bumpEpochAtMs);
    c.AddValue("injectStaleControlAtMs","inject old-target-epoch probe",e.injectStaleControlAtMs);
    c.AddValue("injectPinProbeAtMs","inject relay pin and release probe",e.injectPinProbeAtMs);
    c.AddValue("probeFloodCount","test control flood rate budget",e.probeFloodCount);
    c.AddValue("injectConflict","inject concurrent PREPARE proposals for test",e.injectConflict);
    c.AddValue("injectStalePrepare","inject stale group epoch PREPARE",e.injectStalePrepare);
    c.AddValue("injectLateAck","inject late promotion ACKs",e.injectLateAck);
    c.AddValue("injectLeaderLoss","move source GO away during formation",e.injectLeaderLoss);
    c.AddValue("denyAdmission","test: reject target admission",e.denyAdmission);
    c.AddValue("revokeTargetAfterAdmissionOnce",
        "test: target capacity changes after first admission",e.revokeTargetAfterAdmissionOnce);
    c.AddValue("dropPromotedHello","test: suppress new GO HELLO",e.dropPromotedHello);
    c.AddValue("noCapability","test: reject promotion capability",e.noCapability);
    c.AddValue("noPin","test: reject promotion pin",e.noPin);
    c.AddValue("staleCandidateStatus","test: suppress candidate status",e.staleCandidateStatus);
    c.AddValue("demoteDwellUntilMs","test: minimum dwell end",e.demoteDwellUntilMs);
    c.AddValue("demoteCooldownUntilMs","test: cooldown end",e.demoteCooldownUntilMs);
    c.AddValue("forceDemoteGo","test: GO to request demotion",e.forceDemoteGo);
    c.AddValue("forceDemoteTarget","test: target GO for demotion",e.forceDemoteTarget);
    c.AddValue("forceDemoteAtMs","test: demotion request time",e.forceDemoteAtMs);
    c.AddValue("forceDemoteRetryAtMs","test: retry demotion request time",e.forceDemoteRetryAtMs);
    c.Parse(argc,argv);e.Run();return 0;
}
