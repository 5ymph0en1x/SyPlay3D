#pragma once

namespace sj3d {
// How much of a game is really shown in relief, from its first scene on:
// the menus before it say nothing.
class ReliefShare {
public:
    void add(bool relief) {
        if (!pictures_ && !relief) return;
        ++pictures_;
        relief_+=relief;
    }
    bool intermittent() const { return pictures_>=600 && relief_*2<pictures_; }
    void reset() { *this={}; }
private:
    unsigned long long pictures_=0,relief_=0;
};
} // namespace sj3d
