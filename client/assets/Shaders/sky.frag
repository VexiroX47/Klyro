#version 330 core

uniform mat4 invProjection;
uniform mat4 invView;
uniform vec3 sunDir;
uniform float time;
uniform vec3 zenithColor;
uniform vec3 midColor;
uniform vec3 horizonColor;
uniform vec3 sunColor;
uniform float sunSize;
uniform float cloudAmount;

out vec4 FragColor;

void main()
{
    vec2 position = gl_FragCoord.xy / vec2(1280.0, 720.0) * 2.0 - 1.0;
    vec4 viewPosition = invProjection * vec4(position, 1.0, 1.0);
    vec3 direction = normalize((invView * vec4(viewPosition.xyz, 0.0)).xyz);
    float height = clamp(direction.y * 0.5 + 0.5, 0.0, 1.0);

    vec3 sky = mix(horizonColor, midColor, smoothstep(0.0, 0.45, height));
    sky = mix(sky, zenithColor, smoothstep(0.45, 1.0, height));
    float sun = pow(max(dot(direction, sunDir), 0.0), max(sunSize, 1.0));
    sky += sunColor * sun;
    FragColor = vec4(sky, 1.0);
}
