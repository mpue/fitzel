// The tilt-shift band: where the picture stays sharp. Shared by tiltshift.frag
// (the blur) and composite.frag (the ink of the comic look fades with it), so
// both agree on where the band is. Needs the including shader's uTexel.
//
// A band across the picture, uTiltWidth either side of its middle line, at
// uTiltCenter of the picture's height (0 bottom, 1 top), turned by an angle
// whose normal the CPU hands in. Measured in picture heights, so a band looks
// the same in a wide pane as in a square one. Past the band the blur grows over
// uTiltFalloff to its full width.
uniform float uTiltCenter;    // 0 .. 1: the band's middle line, from the bottom
uniform vec2  uTiltNormal;    // (-sin, cos) of the band's angle
uniform float uTiltWidth;     // half the sharp band, in picture heights
uniform float uTiltFalloff;   // from sharp to fully blurred, in picture heights

// 0 in the band .. 1 fully blurred.
float tiltCoc(vec2 uv) {
    vec2  p = vec2((uv.x - 0.5) * (uTexel.y / uTexel.x), uv.y - uTiltCenter);
    float d = abs(dot(p, uTiltNormal));
    return smoothstep(uTiltWidth, uTiltWidth + max(uTiltFalloff, 1e-3), d);
}
