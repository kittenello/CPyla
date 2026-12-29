#pragma once
#include "common.hpp"

struct ProviderProbe {
    J models;
    std::function<double()> frameMs;
};

struct ProviderSelector {
    using Factory = std::function<ProviderProbe(const string &)>;
    J select(const string &requested, const string &key, const vector<string> &available,
             const Factory &start);
    void invalidate(const string &key);

  private:
    std::mutex guard;
    std::map<string, J> results;
};
