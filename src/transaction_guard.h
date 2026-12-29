#pragma once
#include "model.h"
#include <cstdint>

namespace dpgr_integrated {
enum class HoldReason { None, NotGo, Busy, Followers, Dwell, Cooldown, NoFreshTarget, RoutePinned, ActiveTraffic };
inline HoldReason CanStartMove(const Robot& self,int client,int target,int64_t now) {
    if(self.role!=1)return HoldReason::NotGo;
    if(self.stage!=0)return HoldReason::Busy;
    if(!self.roster.count(client))return HoldReason::Followers;
    const auto it=self.peer.neighbors.find(target);
    if(it==self.peer.neighbors.end()||now-it->second.seen>1300)
        return HoldReason::NoFreshTarget;
    return HoldReason::None;
}
inline HoldReason CanDemote(const Robot& self,int target,int64_t now,bool checkTraffic=false) {
    if(self.role!=1)return HoldReason::NotGo;
    if(self.stage!=0||!self.merging)return HoldReason::Busy;
    if(self.roster.size()!=1)return HoldReason::Followers;
    if(now<self.readyAt)return HoldReason::Dwell;
    if(now<self.cooldownUntil)return HoldReason::Cooldown;
    const auto it=self.peer.neighbors.find(target);
    if(it==self.peer.neighbors.end()||now-it->second.seen>1300)
        return HoldReason::NoFreshTarget;
    for(const auto& [key,until]:self.routePins)
        if(until>now)return HoldReason::RoutePinned;
    if(checkTraffic&&(!self.releasedIntent.empty()||self.dataQueue>0))
        return HoldReason::ActiveTraffic;
    return HoldReason::None;
}
} // namespace dpgr_integrated
