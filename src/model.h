#pragma once
#include "ns3/network-module.h"
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using ns3::Ptr;
using ns3::Socket;

struct Job {int id=0,src=0,dst=0,bytes=0,priority=0;int64_t release=0,deadline=0;
    bool delivered=false,acked=false,expired=false,enabled=true;int missCause=0;
    int64_t receivedAt=-1,ackedAt=-1;};
struct Status {int64_t seen=-1;double x=0,y=0,vx=0,vy=0;int epoch=0,deficit=0;int64_t readyAt=0;
    double goalX=0,goalY=0,goalSpeed=0;
    bool canLead=true;int maxGoCapacity=5,resource=100,queuedBytes=0;
    int64_t nextSendAt=0,observedAt=-1;double uncertaintyM=0;
    bool busy=false;int demandCount=0;};
struct Neighbor {int64_t seen=-1;double x=0,y=0;int epoch=0,capacity=0,via=-1;
    std::set<int> roster;int64_t snapshotEpoch=0;};
struct DataRoute {int nextHop=-1,epoch=0;int64_t seen=-1;};
struct Demand {int src=0,dst=0,bytes=0,priority=0;int64_t deadline=0,seen=0;int epoch=0;
    int64_t ttlMs=3000;};
// A robot owns only its released application intents. The trace loader may retain
// the complete truth for deterministic scheduling and end-of-run accounting.
struct LocalIntent {int id=0,dst=0,bytes=0,priority=0;int64_t deadline=0;};
// Packet-derived GO ledger: a locally routed transfer remains busy until its
// application ACK is observed (or its advertised demand deadline expires).
struct LocalTransfer {int src=-1,dst=-1,bytes=0;int64_t deadline=0;
    bool receiverAcked=false;std::set<int> forwardedFragments;};
struct LocalObservation {int64_t seen=-1;double x=0,y=0;int epoch=0;};
struct SnapshotMember {int id=-1;bool positionKnown=false;double x=0,y=0,vx=0,vy=0;
    double goalX=0,goalY=0,goalSpeed=0,uncertaintyM=0;
    int64_t ageMs=0,readyAt=0;bool busy=false;int queuedBytes=0,demandCount=0;};
struct GoSnapshot {int go=-1,seq=0,capacity=0;int64_t epoch=0,generatedAt=0,
    receivedAt=0,expiresAt=0;double x=0,y=0;
    std::map<int,SnapshotMember> members;};
struct SnapshotAssembly {int seq=0,total=0;int64_t epoch=0,generatedAt=0,
    expiresAt=0;std::map<int,std::string> parts;};
struct U2Candidate {int caseId=0,mover=-1,oldGo=-1,newGo=-1;
    int64_t earliestDetach=0,expectedDeliveryAt=0,conservativeDeliveryAt=0;
    double predictedRangeM=0,uncertaintyM=0,disruptionCost=0;};
struct U2Offer {bool active=false,localReservation=false;int demandId=-1,src=-1,
    dst=-1,remoteGo=-1,remoteSeq=0;int64_t remoteEpoch=0,createdAt=0,
    leaseExpiry=0;std::vector<U2Candidate> candidates;
    int transactionId=0,selectedCase=0,selectedMover=-1,targetGroup=-1;
    int64_t targetEpoch=0,windowStart=0,windowEnd=0,responseAt=-1;
    bool requestSent=false,accepted=false;int retryCount=0;
    std::string requestWire,reservationId;};
struct U3Reservation {int sourceGo=-1,sourceEpoch=0,demandId=-1,src=-1,dst=-1;
    int bytes=0;int64_t deadline=0;
    int caseId=0,mover=-1,targetGo=-1,targetEpoch=0,receiverEpoch=0;
    int64_t leaseExpiry=0,windowStart=0,windowEnd=0;
    std::string reservationId,responseWire;};
struct U3PendingRequest {std::vector<std::string> fields;size_t wireBytes=0;
    int priority=0,source=-1,transaction=0;int64_t deadline=0;};
struct U4Move {bool active=false,freeze=false,permit=false,custody=false;
    int caseId=0,demandId=-1,txn=0,mover=-1,newGo=-1,targetEpoch=0;
    int64_t lease=0,windowStart=0,windowEnd=0,agreementAt=0;
    int64_t leaveAckAt=-1;
    std::string reservationId;};
// Packet-derived custody state. Each robot stores only blobs it actually
// received or originated; the global Job vector remains measurement truth.
struct U5Blob {int id=-1,txn=0,src=-1,dst=-1,relay=-1,oldGo=-1,newGo=-1,
    bytes=0;int64_t deadline=0;std::string digest;
    std::set<int> fragments;bool custodyAcked=false,deliveryStarted=false,
    appAcked=false;};
struct PeerCache {
    std::map<int,Status> status;
    std::map<int,Neighbor> neighbors;
    std::map<int,Demand> demand;
    std::map<int,GoSnapshot> snapshots;
    std::map<int,SnapshotAssembly> snapshotParts;
};
struct RollbackPending {int target=-1,proposal=0,moveEpoch=0;int64_t lease=0;};
struct Robot {
    int id=0,go=0,epoch=1,goEpochCounter=1,moveEpochCounter=0,activeMoveEpoch=0,
        role=0,capacity=5,stage=0,target=-1,
        proposal=0,nextFollower=0,moveSource=-1,moveSourceEpoch=0,
        moveTargetEpoch=0,rollbackTarget=-1;
    bool merging=false,decisionScheduled=false,controlVerified=false;
    int64_t lease=0,slot=0,slotEarliest=0,slotLatest=0,
        readyAt=0,cooldownUntil=0,roleSince=0,outageStart=-1;
    int deficit=0,changes=0,hold=0,rescueAck=0;int64_t goUptime=0;
    std::set<int> roster,delivered;
    std::map<int,int64_t> failedUntil;
    std::map<int,int64_t> recoveryPending;
    std::map<int,int64_t> lastLinkProbeAt;
    std::map<int,int64_t> lastClientContactAt;
    std::map<int,int64_t> recentLeaseExpiredAt;
    PeerCache peer;std::map<int,int64_t> admission;
    std::map<int,int> admissionEpoch;
    std::map<int,int> verified;
    std::map<int,int> admissionSource;
    std::map<int,int> admissionProposal,clientMoveEpoch;
    std::map<int,std::string> admissionToken;
    std::string moveReservationToken;
    std::vector<int> ownedJobs;
    std::map<int,LocalIntent> releasedIntent;
    std::map<int,LocalTransfer> localTransfers;
    // U6 arbitration state is strictly local to this GO. Timestamps in the
    // SD deque count transactional requests, not mandatory snapshot refreshes.
    std::deque<int64_t> u6SdRequestAt;
    std::string u6CoverageKey;
    int64_t u6CoverageFirstSeen=-1,u6CoveragePendingSince=-1,
        u6CoverageCooldownUntil=0,u6ImageBusyUntil=0;
    int u6ImageDemand=-1;
    std::map<int,U5Blob> u5Blobs;
    std::map<int,int> u5Delegated;
    LocalObservation ownObservation;
    std::map<std::pair<int,int>,int64_t> routePins;
    std::map<int,RollbackPending> rollbackPending;
    Ptr<Socket> control,data;
    // Phase B state is owned by this robot; other nodes only learn it via packets.
    double goalX=0,goalY=0,speed=0,velocityX=0,velocityY=0;
    int64_t goalDeadline=-1,goalStarted=-1,goalCompleted=-1;
    int64_t goalNoPathMs=0;
    bool goalActive=false,goalPaused=false;
    int64_t dataPauseAt=-1,dataPauseUntil=-1;
    bool radioDown=false;
    uint64_t demandSeq=0,controlSeq=0,dataSeq=0;
    int floodBudget=20;int64_t floodRefillAt=0;
    std::map<int,int64_t> seenControl;
    std::map<int64_t,int64_t> seenData;
    std::map<int,int> dataOrigin;
    std::map<int,std::set<int>> receivedFragments;
    std::map<int,DataRoute> dataRoutes;
    std::map<int,int64_t> dataLinkSeen,lastJobAttempt,lastDemandAt;
    int64_t nextDataTickAt=0;
    std::map<int,int64_t> seenDemandSeq;
    int dataQueue=0;
    // Phase C: capabilities and lineage are local state, advertised by STATUS.
    bool canLead=true;int maxGoCapacity=5,resource=100,parentGo=-1,promotedChild=-1;
    int64_t lastRoleDecisionAt=0;
    int recoveryOldGo=-1,recoveryTarget=-1;
    int64_t orphanedAt=-1,recoveryAttemptAt=-1,lastLinkProbeRxAt=-1,
        missingRosterSince=-1;
    uint64_t slotDemandGeneration=0;
    int64_t slotProbeAckAt=-1;
    bool slotProbeRejected=false;
    std::map<int,uint64_t> newDemandBySource;
    int snapshotSeq=0;int64_t lastSnapshotAt=-1;
    int64_t snapshotEpoch=0;
    std::string lastSnapshotSignature,snapshotMembershipSignature;
    U2Offer u2Offer;
    std::map<int,int64_t> u2InboundReservations,u2LastHoldAt;
    int u3NextTransaction=0;
    std::map<int,int64_t> u3RetryAfter;
    std::map<std::pair<int,int>,U3Reservation> u3Reservations;
    std::map<std::pair<int,int>,U3PendingRequest> u3Pending;
    bool u3ResolveScheduled=false;
    U4Move u4Move;
    int u7ActiveDemand=-1;
};
