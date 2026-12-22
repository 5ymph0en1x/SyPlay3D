// Only for comparing colours and recording 8-bit evidence. scRGB is linear
// with 1.0 at 80 nits. Keep highlights distinguishable and the scale fixed
// across frames. The original signed FP16 samples supply all output colours.
float3 scrgb_guide(float3 rgb) {
    float3 c = max(rgb, 0.0);
    return sqrt(c / (1.0 + c));
}
