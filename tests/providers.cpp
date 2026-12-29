#include "providers.hpp"

void providerTests() {
    ProviderSelector selector;
    int factories = 0, frames = 0;
    const vector<string> available{"CPUExecutionProvider", "DmlExecutionProvider"};
    const auto model = [](string name) { return J{{"provider", name}}; };
    const auto prepare = [&](const string &name) {
        ++factories;
        const bool gpu = name == "gpu";
        return ProviderProbe{J{{"pose", model(gpu ? "DirectML" : "cpu")}, {"map", model("cpu")}},
                             [&, gpu, i = 0]() mutable {
                                 ++frames;
                                 return ++i <= 2 ? 10000. : gpu ? 11. : 40.;
                             }};
    };
    for (string ep : {"cpu", "gpu", "cuda", "tensorrt"})
        check(selector.select(ep, "test", available, prepare)["selected"] == ep && !factories,
              "an explicit choice must not trigger calibration");
    auto first = selector.select("auto", "config1", available, prepare);
    check(first["selected"] == "gpu" && first["trials"][1]["mixed"] == true &&
              first["trials"][1]["p95_ms"] == 11 && factories == 2 && frames == 18,
          "warmup, effective providers and partial fallback");
    auto again = selector.select("auto", "config1", available, prepare);
    check(again["cached"] == true && again["selected"] == "gpu" && factories == 2,
          "do not remeasure an identical configuration");
    selector.invalidate("config1");
    selector.select("auto", "config1", available, prepare);
    check(factories == 4, "forget a failed provider");
    check(selector.select("auto", "config2", {}, prepare)["selected"] == "cpu" && factories == 5,
          "do not test an absent provider");
    for (string failure : {"setup", "run", "partial", "cpu_only", "tail", "slower"}) {
        const auto result = selector.select("auto", failure, available, [&](const string &name) {
            if (name == "cpu")
                return prepare(name);
            if (failure == "setup")
                throw runtime_error("initialization error");
            if (failure == "cpu_only")
                return prepare("cpu");
            auto probe = prepare(name);
            if (failure == "partial")
                probe.models.erase("map");
            probe.frameMs = [failure, i = 0]() mutable {
                if (failure == "run" && ++i == 4)
                    throw runtime_error("failed frame");
                if (failure == "tail" && ++i == 6)
                    return 160.;
                return failure == "slower" ? 60. : 9.;
            };
            return probe;
        });
        check(result["selected"] == "cpu", "unsafe automatic provider: " + failure);
    }
    std::cout << "Providers: override, warmup, mixed execution, cache, failure and tail latency OK\n";
}
