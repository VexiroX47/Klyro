#version 330 core

uniform vec3 color;
uniform float alpha;
uniform vec3 rectSize;
uniform float radius;
uniform int textMode;
uniform sampler2D fontAtlas;

in vec2 vLocal;
in vec2 vUV;

out vec4 FragColor;

void main()
{
    if (textMode != 0)
    {
        FragColor = vec4(color, alpha * texture(fontAtlas, vUV).r);
        return;
    }

    float a = alpha;
    if (radius > 0.0)
    {
        vec2 halfSize = rectSize.xy * 0.5;
        float r = min(radius, min(halfSize.x, halfSize.y));
        vec2 q = abs(vLocal - halfSize) - halfSize + r;
        float d = length(max(q, 0.0)) - r;
        a *= clamp(0.5 - d, 0.0, 1.0);
    }
    FragColor = vec4(color, a);
}
