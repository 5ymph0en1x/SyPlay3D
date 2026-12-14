// WARP laboratory baseline only. Not packaged, never selected by the player.
#include "framegen.hlsl"
[numthreads(8,8,1)]
void Match(uint3 tid : SV_DispatchThreadID) {
    int2 tile = tid.xy;
    if (any(tile >= blocks)) return;
    int2 p = tile*8+4;
    int2 best = 0;
    float score = cost(p,0);
    [loop] for (int stride=4;stride>=1 && score>.0001;stride>>=1) {
        int2 origin = best;
        int r = stride==4 ? 2 : 1;
        [loop] for (int y=-r;y<=r;++y)
        [loop] for (int x=-r;x<=r;++x) {
            if (x==0 && y==0) continue;
            int2 h = origin + int2(x,y)*stride;
            float s = cost(p,h);
            if (s < score) { best=h; score=s; }
        }
    }
    writeFlow(tile,best,score);
}
