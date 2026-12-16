#version 300 es

/* OpenXMB Switch port — shading for the PS3 wave sheet.
 *
 * This is NOT the console's lines1.fp (that program exists only inside Sony's
 * lines.qrc and is never shipped with OpenXMB). It reproduces the look the
 * reference captures show: three narrow bright strands running along a broad
 * translucent silk sheet, over the month background. Drawn additively, so the
 * month gradient stays visible through the sheet.
 *
 * The console lights a few narrow bands inside the much larger spline surface;
 * this shader does the same with a periodic strand term across the sheet's
 * second parameter, plus a fresnel crest where the sheet turns away from the
 * camera. render_gles.cpp draws the thin pass to the screen and blurs it into a
 * quarter-resolution target for the soft body.
 *
 * Output alpha is 1: the colour is premultiplied (rgb already carries the
 * intensity), so the pass works both on the screen and in the blur target.
 */

precision highp float;
precision highp int;

uniform vec4 u_tint;       // rgb: wave light
uniform vec4 u_material;   // x fill, y opacity, z brightness, w fresnel scale
uniform vec4 u_material2;  // x fresnel power, y edge soft, z crest gain,
                           // w strand count

in vec3 v_ndc;
in vec2 v_uv2;
in float v_fade;

out vec4 FragColor;

void main() {
    vec3 n = normalize(cross(dFdx(v_ndc), dFdy(v_ndc)));
    float fresnel = u_material.w *
                    pow(max(0.0, 1.0 - abs(n.z)), u_material2.x);
    // Narrow strands across the sheet, like the console's three line passes.
    float strand = pow(0.5 + 0.5 * cos(v_uv2.y * 6.28318531 *
                                       max(u_material2.w, 1.0)),
                       6.0);
    // The sheet's own parameter fades its two rims so the ribbon does not end
    // in a hard cut where the folds meet the sheet boundary.
    float edge = 1.0;
    if (u_material2.y > 0.0) {
        float v = abs(v_uv2.y * 2.0 - 1.0);
        edge = 1.0 - smoothstep(1.0 - u_material2.y, 1.0, v);
    }
    float body = (u_material.x + strand * (0.35 + fresnel * 0.9)) * v_fade *
                 edge;
    float alpha = clamp(body * u_material.y * u_material.z, 0.0, 1.0);
    // The crest runs hotter than the body: near-white where the sheet turns
    // away, the month-tinted light everywhere else.
    float crest = clamp(strand * fresnel * u_material2.z, 0.0, 1.0);
    vec3 light = mix(u_tint.rgb, vec3(1.0), crest * 0.6) *
                 (1.0 + crest * 0.6);
    FragColor = vec4(light * alpha, 1.0);
}
