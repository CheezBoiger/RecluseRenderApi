#version 450
layout(location = 0) in vec3 position;
#ifndef SHADOW_PASS
layout(location = 1) in vec3 normal;
#endif
layout(set = 0, binding = 0) uniform Object
{
	vec4 placement; // world translation and scale
	vec4 parameters; // spin, aspect, shadows enabled, tilt
	vec4 tint;
} object;
#ifndef SHADOW_PASS
layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;
layout(location = 2) out vec4 lightPosition;
layout(location = 3) out vec3 color;
layout(location = 4) out float shadowsEnabled;
#endif

vec3 rotate(vec3 p)
{
	float c = cos(object.parameters.x), s = sin(object.parameters.x);
	p = vec3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
	c = cos(object.parameters.w);
	s = sin(object.parameters.w);
	return vec3(p.x, c * p.y - s * p.z, s * p.y + c * p.z);
}

vec4 lightProjection(vec3 p)
{
	vec3 l = normalize(vec3(-0.4, 0.8, -0.6));
	vec3 right = normalize(vec3(0.6, 0.0, -0.4));
	vec3 up = cross(right, l);
	return vec4(dot(p, right) / 9.0, -dot(p, up) / 9.0, (12.0 - dot(p, l)) / 24.0, 1.0);
}

void main()
{
	vec3 p = rotate(position) * object.placement.w + object.placement.xyz;
#ifdef SHADOW_PASS
	gl_Position = lightProjection(p);
#else
	worldPosition = p;
	worldNormal = rotate(normal);
	lightPosition = lightProjection(p);
	color = object.tint.rgb;
	shadowsEnabled = object.parameters.z;
	// Camera at (0, 9, 13), looking at the origin; Vulkan's viewport Y points down.
	float cameraDistance = length(vec2(9.0, 13.0));
	float c = 13.0 / cameraDistance, s = 9.0 / cameraDistance;
	float y = c * p.y - s * p.z;
	float z = cameraDistance - s * p.y - c * p.z;
	gl_Position = vec4(p.x * 2.0 / object.parameters.y, -y * 2.0, 1.002004 * z - 0.1002004, z);
#endif
}
