// AutoBudget uses only completed GPU queries. No CPU frame times, sleeps or
// evidence carried between displays. Keep the same setting for both eyes.
#pragma once
#include <cmath>

namespace sj3d {

class AutoBudget {
    bool light_=false;
    unsigned high_=0, low_=0;
    double period_=0;
public:
    bool light() const { return light_; }
    void reset() { *this={}; }
    void observe(double total,double adjustable,double period) {
        if (!std::isfinite(total) || !std::isfinite(adjustable) || !std::isfinite(period) ||
            period<=0 || total<=0 || adjustable<0 || adjustable>total) {
            high_=low_=0;
            return;
        }
        if (std::abs(period-period_)>.1) {
            reset();
            period_=period;
        }
        if (!light_) {
            high_=total>.85*period && adjustable>.3*period ? high_+1 : 0;
            if (high_>=12) { light_=true; high_=0; }
        } else {
            low_=total<.65*period ? low_+1 : 0;
            if (low_>=90) { light_=false; low_=0; }
        }
    }
};

} // namespace sj3d
