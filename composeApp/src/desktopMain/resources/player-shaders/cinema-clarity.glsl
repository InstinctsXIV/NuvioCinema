//!HOOK MAIN
//!BIND HOOKED
//!DESC Cinema Clarity

float luma(vec3 rgb) {
    return dot(rgb, vec3(0.2126, 0.7152, 0.0722));
}

vec4 hook() {
    vec2 px = HOOKED_pt * 1.5;
    vec4 center = HOOKED_tex(HOOKED_pos);
    float mc = luma(center.rgb);

    float sum =
        luma(HOOKED_tex(HOOKED_pos + vec2(-px.x, -px.y)).rgb) +
        luma(HOOKED_tex(HOOKED_pos + vec2(0.0,   -px.y)).rgb) +
        luma(HOOKED_tex(HOOKED_pos + vec2(px.x,  -px.y)).rgb) +
        luma(HOOKED_tex(HOOKED_pos + vec2(-px.x,  0.0 )).rgb) +
        luma(HOOKED_tex(HOOKED_pos + vec2(px.x,   0.0 )).rgb) +
        luma(HOOKED_tex(HOOKED_pos + vec2(-px.x,  px.y)).rgb) +
        luma(HOOKED_tex(HOOKED_pos + vec2(0.0,    px.y)).rgb) +
        luma(HOOKED_tex(HOOKED_pos + vec2(px.x,   px.y)).rgb);
    float localAvg = sum * 0.125;

    float midtoneWeight = clamp(1.0 - abs(mc * 2.0 - 1.0), 0.0, 1.0);
    float boost = (mc - localAvg) * (0.22 + 0.18 * midtoneWeight);
    float nextLuma = max(mc + boost, 0.0);
    float gain = mc > 1e-4 ? clamp(nextLuma / mc, 0.75, 1.3) : 1.0;

    return vec4(max(center.rgb * mix(1.0, gain, 0.8), vec3(0.0)), center.a);
}
