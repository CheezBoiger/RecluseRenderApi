#version 450
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(set = 0, binding = 0) uniform Scene
{
	vec4 model[3]; // rows of the object-to-world transform
	vec4 cameraPosition;
	vec4 cameraRight;
	vec4 cameraUp;
	vec4 cameraForward;
	vec4 view; // width, height, tan(half vertical fov), reflectivity
} scene;
layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;

void main()
{
	vec4 local = vec4(position, 1.0);
	worldPosition = vec3(dot(scene.model[0], local), dot(scene.model[1], local), dot(scene.model[2], local));
	worldNormal = vec3(dot(scene.model[0].xyz, normal), dot(scene.model[1].xyz, normal), dot(scene.model[2].xyz, normal));

	vec3 offset = worldPosition - scene.cameraPosition.xyz;
	float depth = dot(offset, scene.cameraForward.xyz);
	const float nearPlane = 0.1, farPlane = 100.0;
	// Vulkan's viewport Y points down.
	gl_Position = vec4(dot(offset, scene.cameraRight.xyz) / (scene.view.z * scene.view.x / scene.view.y),
					   -dot(offset, scene.cameraUp.xyz) / scene.view.z,
					   farPlane / (farPlane - nearPlane) * (depth - nearPlane),
					   depth);
}
