// Signal Tide — original Untz wallpaper.
void mainImage(out vec4 color, in vec2 pixel) {
    vec2 uv = pixel / iResolution.xy;
    vec2 p = (2. * pixel - iResolution.xy) / iResolution.y;
    vec3 shade = vec3(.009, .027, .045) * (1. - .26 * min(length(p), 2.));
    float hz = .006 + .19 * pow(clamp(uv.x, 0., 1.), 2.5);
    float band = texture(iChannel0, vec2(hz, .25)).x;
    float wave = 2. * texture(iChannel0, vec2(uv.x, .75)).x - 1.;
    float alpha = 0.;
    for (int i = 0; i < 8; ++i) {
        float k = float(i);
        float line = .067 * (k - 3.5) + .09 * sin(2.3 * p.x + .78 * iTime + k * .4)
            + .12 * band * sin(4. * p.x - iTime + k) + .20 * wave;
        float d = abs(p.y - line);
        vec3 tint = mix(vec3(.05, .64, .49), vec3(.25, .29, .74), k / 7.);
        alpha += .26 * exp(-d * 32.) + .64 * exp(-d * 115.);
        shade += tint * (.12 * exp(-d * 23.) + .37 * exp(-d * 160.)) *
            (.52 + .48 * iAudioLevel);
    }
    color = vec4(shade, alpha);
}
