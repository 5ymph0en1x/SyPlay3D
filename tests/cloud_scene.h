#pragma once
#include "core/depth_signals.h"
#include <algorithm>
#include <cmath>

namespace sj3d::test {
// Analytic perspective camera. Intersect each ray with tilted panels and
// the far wall. Gaps reveal a different textured surface as the eye moves.
// All colours are in the bottom fifteen levels, including the edges.
inline SignalGrid corridor(float step,float advance=.068f,float turn=.003f,float focal=80.f) {
    SignalGrid grid;
    const float angle=turn*step,c=std::cos(angle),s=std::sin(angle);
    const float tx=advance*step,ty=.014f*step;
    for(int y=0;y<90;y++)for(int x=0;x<160;x++) {
        const float u=(float(x)-79.5f)/focal,v=(float(y)-44.5f)/focal;
        const float dx=c*u+s,dz=c-s*u;
        float z=7.f/dz;
        int panel=0;
        for(int row=-1;row<=1;++row)for(int col=-3;col<=3;++col) {
            const float X=1.08f*float(col),Y=1.04f*float(row);
            const float a=.23f*float((row+col+6)%3-1),b=.19f*float((col-row+6)%3-1);
            const float dist=3.6f+.24f*float((col+2*row+6)%3);
            const float t=(dist+a*(tx-X)+b*(ty-Y))/(dz-a*dx-b*v);
            if(t>0 && t<z && std::abs(dx*t+tx-X)<.39f && std::abs(v*t+ty-Y)<.38f) {
                z=t;panel=4+col+7*(row+1);
            }
        }
        const float X=tx+dx*z,Y=ty+v*z;
        const int check=int(std::floor(4*X))^int(std::floor(5*Y));
        const auto shade=unsigned(panel?9+panel%3:2)+unsigned(check&1)*4;
        grid[y*160+x]={shade*0x010101u,.01f/z};
    }
    return grid;
}
} // namespace sj3d::test