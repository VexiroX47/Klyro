#version 330 core

layout(location = 0) in vec2 aPosition;

uniform vec3 screenSize;
uniform vec3 rectPos;
uniform vec3 rectSize;

out vec2 vLocal;

void main()
{
    vLocal = aPosition * rectSize.xy;
    vec2 pixel = rectPos.xy + aPosition * rectSize.xy;
    vec2 clip = vec2(
        pixel.x / screenSize.x * 2.0 - 1.0,
        1.0 - pixel.y / screenSize.y * 2.0
    );
    gl_Position = vec4(clip, 0.0, 1.0);
}
