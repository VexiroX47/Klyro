#version 330 core

layout(location = 0) in vec2 aPosition;
layout(location = 1) in float aCoverage;

uniform vec3 screenSize;
uniform vec3 rectPos;
uniform vec3 rectSize;
uniform float rectRotation;
uniform int textMode;

out vec2 vLocal;
out float vCoverage;

void main()
{
    if (textMode != 0)
    {
        vLocal = vec2(0.0);
        vCoverage = aCoverage;
        vec2 clip = vec2(
            aPosition.x / screenSize.x * 2.0 - 1.0,
            1.0 - aPosition.y / screenSize.y * 2.0
        );
        gl_Position = vec4(clip, 0.0, 1.0);
        return;
    }

    vCoverage = 1.0;
    vLocal = aPosition * rectSize.xy;
    vec2 offset = vLocal - rectSize.xy * 0.5;
    float c = cos(rectRotation);
    float s = sin(rectRotation);
    vec2 rotated = vec2(offset.x * c - offset.y * s,
                        offset.x * s + offset.y * c);
    vec2 pixel = rectPos.xy + rectSize.xy * 0.5 + rotated;
    vec2 clip = vec2(
        pixel.x / screenSize.x * 2.0 - 1.0,
        1.0 - pixel.y / screenSize.y * 2.0
    );
    gl_Position = vec4(clip, 0.0, 1.0);
}
