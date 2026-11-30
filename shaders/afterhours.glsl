// Afterhours — original Untz wallpaper.
void mainImage(out vec4 color, in vec2 pixel) {
    vec2 p = (2. * pixel - iResolution.xy) / iResolution.y;
    float horizon = -.16;
    vec3 sky = mix(vec3(.022, .048, .08), vec3(.003, .009, .023),
                   smoothstep(horizon, .95, p.y));
    float body = length(p - vec2(.17, .31));
    float radius = .24 + .035 * iAudioBass;
    float sun = 1. - smoothstep(radius, radius + .003, body);
    float stripes = smoothstep(.12, .43, p.y) +
        (1. - smoothstep(.12, .43, p.y)) * step(.22, fract(p.y * 47.));
    sky += vec3(1., .26, .12) * (.13 * exp(-5. * body) + sun * stripes * .74);
    float alpha = sun * stripes + .28 * exp(-18. * max(body - radius, 0.));
    if (p.y < horizon) {
        float depth = horizon - p.y;
        vec2 cell = vec2(p.x / depth, 1. / depth - iTime * 1.6);
        vec2 edge = abs(fract(cell + .5) - .5) / max(fwidth(cell), vec2(.001));
        float grid = 1. - smoothstep(.5, 1.45, min(edge.x, edge.y));
        sky = mix(vec3(.004, .017, .023), vec3(.036, .46, .37),
                  min(.8, grid * smoothstep(0., .2, depth) * (.32 + .42 * iAudioLevel)));
        alpha = grid * smoothstep(0., .2, depth) * (.52 + .48 * iAudioLevel);
    }
    color = vec4(sky * (1. - .25 * smoothstep(.62, 1.65, length(p))), alpha);
}
