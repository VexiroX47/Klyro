#version 330 core

uniform vec3 color;
uniform float alpha;
uniform vec3 rectSize;
uniform float radius;

in vec2 vLocal;

out vec4 FragColor;

void main()
{
    float a = alpha;
    if (radius > 0.0)
    {
        vec2 half = rectSize.xy * 0.5;
        float r = min(radius, min(half.x, half.y));
        vec2 q = abs(vLocal - half) - half + r;
        float d = length(max(q, 0.0)) - r;
        a *= clamp(0.5 - d, 0.0, 1.0);
    }
    FragColor = vec4(color, a);
}
