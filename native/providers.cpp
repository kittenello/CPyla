#include "providers.hpp"
#include <algorithm>
#include <cmath>

J ProviderSelector::select(const string &requested, const string &key, const vector<string> &available,
                           const Factory &start) {
    J result = {{"requested", requested}, {"selected", requested}, {"cached", false}, {"trials", J::array()}};
    if (requested != "auto")
        return result;

    lock_guard lock(guard);
    if (auto found = results.find(key); found != results.end()) {
        auto cached = found->second;
        cached["cached"] = true;
        return cached;
    }
    vector<string> candidates{"cpu"};
    for (auto [ep, name] : {std::pair{"DmlExecutionProvider", "gpu"},
                            {"CUDAExecutionProvider", "cuda"},
                            {"TensorrtExecutionProvider", "tensorrt"}})
        if (std::ranges::find(available, ep) != available.end())
            candidates.emplace_back(name);
    result["selected"] = "cpu";
    result["available"] = available;
    constexpr int warmup = 2, samples = 7;
    result["warmup"] = warmup;
    double best = INFINITY;
    vector<string> reference;
    for (const auto &candidate : candidates) {
        J trial = {{"candidate", candidate}};
        try {
            auto probe = start(candidate);
            vector<string> names;
            int cpu = 0;
            for (const auto &[name, model] : probe.models.items()) {
                const auto provider = model.at("provider").get<string>();
                if (provider == "off")
                    continue;
                names.push_back(name);
                cpu += provider == "cpu";
            }
            trial["cpu_models"] = cpu;
            trial["models"] = names.size();
            trial["mixed"] = cpu > 0 && cpu < names.size();
            check(!names.empty(), "no active models");
            if (candidate == "cpu")
                reference = names;
            else {
                check(cpu < names.size(), "all models fell back to CPU");
                check(reference.empty() || names == reference, "provider skipped a model");
            }
            vector<double> times;
            for (int i = 0; i < warmup + samples; i++) {
                const double ms = probe.frameMs();
                check(std::isfinite(ms) && ms > 0, "invalid provider time");
                if (i >= warmup)
                    times.push_back(ms);
            }
            std::ranges::sort(times);
            const double p50 = times[samples / 2], p95 = times.back();
            trial["samples"] = samples;
            trial["p50_ms"] = p50;
            trial["p95_ms"] = p95;
            const double score = .65 * p50 + .35 * p95;
            if (score < best * .97) {
                best = score;
                result["selected"] = candidate;
            }
        } catch (const std::exception &error) {
            trial["error"] = error.what();
        }
        result["trials"].push_back(std::move(trial));
    }
    if (std::isfinite(best)) {
        if (results.size() >= 8)
            results.erase(results.begin());
        results.emplace(key, result);
    } else
        result["fallback"] = "no successful calibration, trying CPU";
    return result;
}

void ProviderSelector::invalidate(const string &key) {
    lock_guard lock(guard);
    results.erase(key);
}
