//!HOOK MAIN
//!BIND HOOKED
//!DESC Contrast Adaptive Sharpening (CAS)

vec4 hook() {
    float sharp = 0.45;
    vec2 px = HOOKED_pt;

    vec4 center = HOOKED_tex(HOOKED_pos);
    vec3 a = HOOKED_tex(HOOKED_pos + vec2(-px.x, -px.y)).rgb;
    vec3 b = HOOKED_tex(HOOKED_pos + vec2(0.0,   -px.y)).rgb;
    vec3 c = HOOKED_tex(HOOKED_pos + vec2(px.x,  -px.y)).rgb;
    vec3 d = HOOKED_tex(HOOKED_pos + vec2(-px.x,  0.0 )).rgb;
    vec3 e = center.rgb;
    vec3 f = HOOKED_tex(HOOKED_pos + vec2(px.x,   0.0 )).rgb;
    vec3 g = HOOKED_tex(HOOKED_pos + vec2(-px.x,  px.y)).rgb;
    vec3 h = HOOKED_tex(HOOKED_pos + vec2(0.0,    px.y)).rgb;
    vec3 i = HOOKED_tex(HOOKED_pos + vec2(px.x,   px.y)).rgb;

    vec3 minCross = min(min(d, e), min(f, min(b, h)));
    vec3 maxCross = max(max(d, e), max(f, max(b, h)));
    vec3 minBox = min(minCross, min(min(a, c), min(g, i)));
    vec3 maxBox = max(maxCross, max(max(a, c), max(g, i)));

    vec3 minRgb = minCross + minBox;
    vec3 maxRgb = maxCross + maxBox;
    vec3 peakMax = max(vec3(2.0), maxRgb);
    vec3 rcpMax = vec3(1.0) / max(maxRgb, vec3(1e-5));
    vec3 amp = clamp(min(minRgb, peakMax - maxRgb) * rcpMax, 0.0, 1.0);
    amp = sqrt(amp);

    float peak = -1.0 / mix(8.0, 5.0, sharp);
    vec3 w = amp * peak;
    vec3 rcpWeight = vec3(1.0) / (1.0 + 4.0 * w);

    vec3 outRgb = clamp(((b + d + f + h) * w + e) * rcpWeight, minBox, maxBox);
    return vec4(outRgb, center.a);
}
