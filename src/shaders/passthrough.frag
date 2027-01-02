#version 450
// HDR output in Vulkan games with the filter off: the game's picture into the 16-bit float swapchain image, decoded with
// gamma 2.2 (the curve SDR games were made on) and scaled so white sits at Windows' SDR content brightness
// (scRGB 1.0 = 80 nits). Direct3D 11 and 12 do the same in HLSL (kPassThroughHlsl).

layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) out vec4 color;
layout(push_constant) uniform Params {
    float scale;
    int   linear;   // 1 = the sampler decoded sRGB: put the curve back first
} P;

void main() {
    vec3 c = max(texelFetch(picture, ivec2(gl_FragCoord.xy), 0).rgb, 0.0);
    if (P.linear != 0) c = mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThan(c, vec3(0.0031308)));
    color = vec4(pow(c, vec3(2.2)) * P.scale, 1.0);
}
