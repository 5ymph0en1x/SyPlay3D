// The command line of the three programs: --name value, --flag, and what is
// left over.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

namespace sj3d {

class Args {
public:
    Args(int argc, char** argv) : all_(argv + 1, argv + argc), used_(all_.size()) {}

    bool flag(const char* name) {
        known_.insert(name);
        for (size_t i = 0; i < all_.size(); ++i)
            if (all_[i] == name) return used_[i] = true;
        return false;
    }
    // The value after `name`, or null.
    const char* value(const char* name) {
        known_.insert(name);
        for (size_t i = 0; i + 1 < all_.size(); ++i)
            if (all_[i] == name) {
                used_[i] = used_[i + 1] = true;
                return all_[i + 1].c_str();
            }
        return nullptr;
    }
    double number(const char* name, double fallback) {
        const char* text = value(name);
        if (!text) return fallback;
        char* end = nullptr;
        const double v = std::strtod(text, &end);
        if (end == text || *end) {
            std::fprintf(stderr, "%s: \"%s\" is not a number\n", name, text);
            std::exit(2);
        }
        return v;
    }
    // What no option took. Call it last; an unknown option ends the program.
    std::vector<std::string> rest() const {
        std::vector<std::string> out;
        for (size_t i = 0; i < all_.size(); ++i) {
            if (used_[i]) continue;
            if (all_[i].rfind("--", 0) == 0) {
                std::fprintf(stderr, "unknown option or missing value: %s\n",
                             all_[i].c_str());
                std::exit(2);
            }
            out.push_back(all_[i]);
        }
        return out;
    }

private:
    std::vector<std::string> all_;
    std::vector<bool> used_;
    std::set<std::string> known_;
};

}  // namespace sj3d
