cbuffer Constants : register(b0) {
    float4x4 mvp;
    float time;
    float3 _pad;
};

struct PS_INPUT {
    float4 pos : SV_POSITION;
    float3 color : COLOR;
    float3 localPos : TEXCOORD0;
};

// HSV to RGB conversion
float3 hsv2rgb(float3 c) {
    float3 p = abs(frac(c.xxx + float3(1.0, 2.0/3.0, 1.0/3.0)) * 6.0 - 3.0);
    return c.z * lerp(float3(1,1,1), saturate(p - 1.0), c.y);
}

float4 main(PS_INPUT input) : SV_TARGET {
    // Normalized height within triangle (0 at bottom, 1 at top)
    float h = (input.localPos.y + 2.5) / 5.0;

    // Scrolling rainbow: hue shifts with time and height
    float hue = frac(h - time * 0.3);
    float3 rainbow = hsv2rgb(float3(hue, 0.85, 1.0));

    // Blend with vertex color for variety
    float3 finalColor = lerp(input.color, rainbow, 0.7);
    return float4(finalColor, 1.0);
}
