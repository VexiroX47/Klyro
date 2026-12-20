#version 330 core

in vec3 vWorldPosition;
in vec3 vNormal;
in vec2 vUv;
in vec4 vLightSpacePosition;

out vec4 FragColor;

uniform vec3 viewPos;
uniform vec3 lightDir;
uniform vec3 sunColor;
uniform vec3 skyColor;
uniform vec3 groundColor;
uniform vec3 fogColor;
uniform float fogDensity;
uniform float fill;

uniform vec3 color;
uniform float alpha;
uniform float specStrength;
uniform float shininess;
uniform float checker;
uniform float alphaCutoff;

uniform sampler2D baseColorMap;
uniform sampler2D normalMap;
uniform sampler2D metalRoughMap;
uniform sampler2D shadowMap;

uniform int hasBaseColorMap;
uniform int hasNormalMap;
uniform int hasMetalRoughMap;
uniform int useOcclusion;

float shadowAmount(vec4 lightPosition)
{
    vec3 projection = lightPosition.xyz / lightPosition.w;
    projection = projection * 0.5 + 0.5;
    if (projection.z > 1.0 || projection.x < 0.0 || projection.x > 1.0 ||
        projection.y < 0.0 || projection.y > 1.0)
        return 0.0;

    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            float closest = texture(shadowMap, projection.xy +
                                    vec2(float(x), float(y)) * texelSize).r;
            shadow += projection.z - 0.002 > closest ? 1.0 : 0.0;
        }
    }
    return shadow / 9.0;
}

void main()
{
    vec3 albedo = color;
    if (hasBaseColorMap != 0)
        albedo *= pow(texture(baseColorMap, vUv).rgb, vec3(2.2));

    vec3 normal = normalize(vNormal);
    vec3 light = normalize(-lightDir);
    float diffuse = max(dot(normal, light), 0.0);
    float shadow = shadowAmount(vLightSpacePosition);
    float direct = mix(diffuse, fill, shadow);

    vec3 viewDirection = normalize(viewPos - vWorldPosition);
    vec3 halfVector = normalize(light + viewDirection);
    float specular = pow(max(dot(normal, halfVector), 0.0), max(shininess, 1.0)) * specStrength;

    vec3 ambient = (skyColor + groundColor) * 0.5;
    vec3 lit = albedo * (ambient + sunColor * direct) + sunColor * specular;

    float distanceToCamera = length(viewPos - vWorldPosition);
    float fog = 1.0 - exp(-fogDensity * fogDensity * distanceToCamera * distanceToCamera);
    lit = mix(lit, fogColor, clamp(fog, 0.0, 1.0));

    FragColor = vec4(lit, alpha);
}
