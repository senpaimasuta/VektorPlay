// VektorPlay capture card enhancement (runs on the GPU)
// Contrast-adaptive sharpening (in the spirit of AMD FidelityFX CAS) + contrast / saturation.
#version 440
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float sharpness;   // 0 = off .. 1 = strong
    float saturation;  // 1 = neutral
    float contrast;    // 1 = neutral
    float levels;      // 1 = expand limited range (16-235) to full range (fixes a washed-out picture)
    float denoise;     // 0 .. 1: smooth compression (MJPEG) noise on flat areas, keep edges
    vec2 texel;        // 1.0 / source size in pixels
};

layout(binding = 1) uniform sampler2D source;

void main()
{
    vec2 uv = qt_TexCoord0;
    vec3 c = texture(source, uv).rgb;
    vec3 n = texture(source, uv + vec2(0.0, -texel.y)).rgb;
    vec3 w = texture(source, uv + vec2(-texel.x, 0.0)).rgb;
    vec3 e = texture(source, uv + vec2(texel.x, 0.0)).rgb;
    vec3 s = texture(source, uv + vec2(0.0, texel.y)).rgb;

    if (denoise > 0.001) {
        // edge-aware smoothing: only where the neighbourhood is flat
        vec3 avg = (c * 4.0 + n + w + e + s) * 0.125;
        vec3 d = max(max(abs(n - c), abs(s - c)), max(abs(w - c), abs(e - c)));
        float flat_area = 1.0 - smoothstep(0.03, 0.12, max(d.r, max(d.g, d.b)));
        c = mix(c, avg, denoise * flat_area);
    }

    vec3 col = c;
    if (sharpness > 0.001) {
        vec3 mn = min(c, min(min(n, w), min(e, s)));
        vec3 mx = max(c, max(max(n, w), max(e, s)));
        // Less sharpening where local contrast is already high -> no halos.
        vec3 amp = sqrt(clamp(min(mn, 2.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
        float peak = -1.0 / mix(8.0, 4.5, sharpness);
        vec3 wt = amp * peak;
        col = clamp((c + (n + w + e + s) * wt) / (1.0 + 4.0 * wt), 0.0, 1.0);
    }

    if (levels > 0.5)
        col = (col - 16.0 / 255.0) * (255.0 / 219.0);

    col = (col - 0.5) * contrast + 0.5;
    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = mix(vec3(luma), col, saturation);

    fragColor = vec4(clamp(col, 0.0, 1.0), 1.0) * qt_Opacity;
}
