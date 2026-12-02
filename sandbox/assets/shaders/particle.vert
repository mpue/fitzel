#version 330 core

// One camera-facing quad per particle. There is no per-vertex buffer at all --
// the four corners come from gl_VertexID as a triangle strip, so the only thing
// crossing the bus is the per-instance stream. Same trick billboard.vert uses for
// the tree impostors.
layout(location = 0) in vec3  iPos;
layout(location = 1) in float iSize;   // world metres across
layout(location = 2) in float iRot;    // radians about the view axis
layout(location = 3) in vec4  iColor;  // rgb premultiplied by brightness, a = fade
layout(location = 4) in vec3  iVel;    // for the stretched (spark) form
layout(location = 5) in float iFrame;  // sprite-sheet frame, blended with the next
layout(location = 6) in float iFlip;   // 1 = mirrored left to right

uniform mat4  uViewProj;
#include "camrel.glsl"
uniform vec3  uCamRight;
uniform vec3  uCamUp;
// Metres of extra length per m/s of particle speed. 0 = a plain round billboard;
// anything above turns the quad along its travel, which is what makes sparks and
// rain read as streaks rather than dots.
uniform float uStretch;
// The sprite sheet: columns, rows (frames read along the rows from the top), and
// whether the texture was loaded bottom row first (Texture::bottomUp).
uniform vec2  uSheet;
uniform int   uBottomUp;
uniform float uAspect;   // the quad's width over its height

out vec2 vUv;            // the quad, 0..1
out vec2 vUvA, vUvB;     // this frame's place in the sheet, and the next one's
out float vBlend;        // how far along to the next
out vec4 vColor;
out vec3 vWorld;

vec2 frameUv(float f, vec2 local) {
    float col = mod(f, uSheet.x);
    float row = floor(f / uSheet.x);
    float v = uBottomUp == 1 ? 1.0 - (row + 1.0 - local.y) / uSheet.y
                             : (row + local.y) / uSheet.y;
    return vec2((col + local.x) / uSheet.x, v);
}

void main() {
    vec2 c = vec2((gl_VertexID == 1 || gl_VertexID == 3) ?  0.5 : -0.5,
                  (gl_VertexID >= 2)                     ?  0.5 : -0.5);
    vUv    = c + 0.5;
    vColor = iColor;

    float frames = uSheet.x * uSheet.y;
    float f0 = floor(iFrame);
    vBlend = iFrame - f0;
    vec2 local = vec2(iFlip > 0.5 ? 1.0 - vUv.x : vUv.x, vUv.y);
    vUvA = frameUv(f0, local);
    vUvB = frameUv(mod(f0 + 1.0, frames), local);

    vec3  right = uCamRight, up = uCamUp;
    float sx = iSize * uAspect, sy = iSize;
    vec2  r  = c;

    if (uStretch > 0.0 && dot(iVel, iVel) > 1.0e-4) {
        // Lay the long axis along the direction of travel and grow it with speed.
        // The other axis is whatever is perpendicular to that ON SCREEN, so the
        // streak keeps its width however the camera is turned. Rotation is
        // ignored here: the velocity has already decided which way it points.
        vec3 dir  = normalize(iVel);
        vec3 view = normalize(iPos - uCamPos);
        vec3 sd   = cross(view, dir);
        if (dot(sd, sd) > 1.0e-6) {
            up    = dir;
            right = normalize(sd);
            sy    = iSize + length(iVel) * uStretch;
        }
    } else {
        float s = sin(iRot), co = cos(iRot);
        r = vec2(c.x * co - c.y * s, c.x * s + c.y * co);
    }

    vWorld      = iPos + right * (r.x * sx) + up * (r.y * sy);
    gl_Position = clipOf(vWorld);
}
