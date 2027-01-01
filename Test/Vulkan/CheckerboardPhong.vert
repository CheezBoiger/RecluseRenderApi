#version 450
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(set = 0, binding = 0) uniform Object
{
	vec4 rotation;  // cos(spin), sin(spin), aspect ratio, unused
	vec4 placement; // x offset, cos(tilt), sin(tilt), unused
} object;
layout(location = 0) out vec3 viewPosition;
layout(location = 1) out vec3 viewNormal;
layout(location = 2) out vec2 textureCoordinate;

// Spins about Y, then tilts about X. +Y points down the screen, and +Z away from the camera.
vec3 rotate(vec3 v)
{
	float c = object.rotation.x;
	float s = object.rotation.y;
	vec3 p = vec3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
	float tc = object.placement.y;
	float ts = object.placement.z;
	return vec3(p.x, tc * p.y - ts * p.z, ts * p.y + tc * p.z);
}

void main()
{
	vec3 p = rotate(position) + vec3(object.placement.x, 0.0, 7.0);
	viewPosition = p;
	viewNormal = rotate(normal);
	textureCoordinate = uv;
	// Perspective projection with near = 0.1 and far = 100.
	gl_Position = vec4(p.x * 2.2 / object.rotation.z, p.y * 2.2, 1.001001 * p.z - 0.1001001, p.z);
}
