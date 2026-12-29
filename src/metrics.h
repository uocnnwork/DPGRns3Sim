#pragma once
#include "model.h"
#include <cstdint>
#include <vector>

namespace dpgr_integrated {
struct JobTotals {
    int64_t offered=0,timely=0,acked=0;
    int complete=0,missWait=0,missBlackout=0,missPath=0;
};
inline JobTotals SummarizeJobs(const std::vector<Job>& jobs,int64_t now,
                              bool includeFuture=false) {
    JobTotals out;
    for(const auto& j:jobs) {
        if(!j.enabled)continue;
        if(!includeFuture&&j.release>now)continue;
        out.offered+=j.bytes;
        if(j.delivered){out.timely+=j.bytes;++out.complete;}
        if(j.acked)out.acked+=j.bytes;
        if(includeFuture&&!j.delivered) {
            if(j.missCause==2)++out.missBlackout;
            else if(j.missCause==3)++out.missPath;
            else ++out.missWait;
        }
    }
    return out;
}
} // namespace dpgr_integrated
