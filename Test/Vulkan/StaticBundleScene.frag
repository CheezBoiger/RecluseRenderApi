#version 450
layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec4 lightPosition;
layout(location = 3) in vec3 color;
layout(location = 4) in float shadowsEnabled;
layout(set = 0, binding = 1) uniform texture2D shadowMap;
layout(set = 0, binding = 2) uniform sampler shadowSampler;
layout(location = 0) out vec4 outputColor;

void main()
{
	vec3 n = normalize(worldNormal);
	vec3 l = normalize(vec3(-0.4, 0.8, -0.6));
	float diffuse = max(dot(n, l), 0.0);
	vec3 v = normalize(vec3(0.0, 9.0, 13.0) - worldPosition);
	float specular = diffuse > 0.0 ? pow(max(dot(reflect(-l, n), v), 0.0), 32.0) : 0.0;
	vec3 projected = lightPosition.xyz / lightPosition.w;
	vec2 uv = projected.xy * 0.5 + 0.5;
	float visibility = 1.0;
	if (shadowsEnabled > 0.5 && all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))) && projected.z >= 0.0 && projected.z <= 1.0)
	{
		vec2 texel = 1.0 / vec2(textureSize(sampler2D(shadowMap, shadowSampler), 0));
		float bias = max(0.0015 * (1.0 - diffuse), 0.0006);
		visibility = 0.0;
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x)
			{
				float depth = texture(sampler2D(shadowMap, shadowSampler), uv + vec2(x, y) * texel).r;
				visibility += projected.z - bias <= depth ? 1.0 / 9.0 : 0.0;
			}
	}
	outputColor = vec4(color * (0.18 + 0.82 * diffuse * visibility) + vec3(0.25 * specular * visibility), 1.0);
}
