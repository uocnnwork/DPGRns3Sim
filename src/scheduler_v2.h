#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace dpgr_r0b {

enum class Destination { SourceGroup, TargetGroup, Unknown };
struct Flow {
    int64_t releaseMs = 0, deadlineMs = 0;
    uint32_t bytes = 0;
    int priority = 1;
    Destination destination = Destination::Unknown;
};
struct Input {
    int64_t nowMs = 0, windowStartMs = 0, windowEndMs = 0, leaseEndMs = 0;
    int64_t joinBoundMs = 900, drainMs = 200, clockGuardMs = 0;
    int64_t commitBudgetMs = 350, pauseLeadMs = 200;
    int64_t maxWaitMs = 1000, contactEndMs = std::numeric_limits<int64_t>::max();
    int64_t applicationLatestStartMs = std::numeric_limits<int64_t>::max();
    int64_t stepMs = 100;
    uint32_t inFlightBytes = 0, serviceBytesPerMs = 6;
    double improvementMargin = 0.25;
};
struct Candidate {
    int64_t timeMs = -1;
    double cost = std::numeric_limits<double>::infinity();
    uint64_t missedBytes = 0;
    uint64_t interruptedBytes = 0;
    std::string reason;
};
struct Selection {
    Candidate earliest;
    Candidate selected;
    std::vector<Candidate> candidates;
    int64_t latestMs = -1;
};
inline int64_t CeilStep(int64_t value, int64_t step)
{
    return ((value + step - 1) / step) * step;
}
inline Selection Select(const Input& x, const std::vector<Flow>& flows)
{
    Selection result;
    if (x.stepMs <= 0 || x.serviceBytesPerMs == 0 || x.maxWaitMs < 0 ||
        x.joinBoundMs < 0 || x.clockGuardMs < 0 || x.commitBudgetMs < 0 ||
        x.pauseLeadMs < 0 || x.improvementMargin < 0) return result;
    // The source GO still needs time for COMMIT_ACK and the client permit/pause.
    const int64_t earliest = CeilStep(std::max({x.windowStartMs,
        x.nowMs + x.commitBudgetMs + x.pauseLeadMs,
        x.nowMs + x.drainMs + x.pauseLeadMs}), x.stepMs);
    const int64_t latest = std::min({x.windowEndMs,
        x.leaseEndMs - x.joinBoundMs - x.clockGuardMs,
        x.contactEndMs - x.joinBoundMs - x.clockGuardMs,
        x.applicationLatestStartMs,
        earliest + x.maxWaitMs});
    result.latestMs = latest;
    if (earliest > latest) return result;
    for (int64_t time = earliest; time <= latest; time += x.stepMs)
    {
        Candidate c;
        c.timeMs = time;
        const int64_t pauseStart = time - x.pauseLeadMs;
        const int64_t resume = time + x.joinBoundMs + x.clockGuardMs;
        double missedWeighted = 0.0, interruptedWeighted = 0.0;
        for (const auto& f : flows)
        {
            if (f.bytes == 0 || f.deadlineMs <= x.nowMs ||
                f.releaseMs >= f.deadlineMs ||
                f.destination == Destination::Unknown) continue;
            const int64_t release = std::max(f.releaseMs, x.nowMs);
            const int64_t rate = x.serviceBytesPerMs;
            uint64_t service = 0;
            if (f.destination == Destination::SourceGroup && pauseStart > release)
                service = std::min<uint64_t>(f.bytes,
                    static_cast<uint64_t>(std::max<int64_t>(0,
                        std::min(pauseStart, f.deadlineMs) - release)) * rate);
            if (f.destination == Destination::TargetGroup && f.deadlineMs > resume)
                service = std::min<uint64_t>(f.bytes,
                    static_cast<uint64_t>(std::max<int64_t>(0, f.deadlineMs -
                        std::max(release, resume))) * rate);
            const uint64_t miss = f.bytes - service;
            c.missedBytes += miss;
            missedWeighted += (static_cast<double>(miss) / 256.0) * f.priority;
            if (release < resume && f.deadlineMs > pauseStart &&
                release >= pauseStart && f.destination == Destination::TargetGroup)
            {
                c.interruptedBytes += f.bytes;
                interruptedWeighted += (static_cast<double>(f.bytes) / 256.0) *
                                       f.priority;
            }
        }
        // A bounded in-flight pause may cause retransmission after join.
        c.interruptedBytes += x.inFlightBytes;
        c.cost = missedWeighted + 0.10 * interruptedWeighted +
                 0.10 * static_cast<double>(x.inFlightBytes) / 256.0 +
                 0.001 * (time - earliest);
        c.reason = time == earliest ? "earliest_safe" : "forecast_gain";
        result.candidates.push_back(c);
    }
    result.earliest = result.candidates.front();
    result.selected = result.earliest;
    for (const auto& c : result.candidates)
        if (c.cost + x.improvementMargin < result.selected.cost)
            result.selected = c;
    // Do not wait if the candidate's gain over the earliest slot is marginal.
    if (result.earliest.cost - result.selected.cost < x.improvementMargin)
        result.selected = result.earliest;
    return result;
}
} // namespace dpgr_r0b
