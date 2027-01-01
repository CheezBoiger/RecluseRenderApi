#version 450
layout(location = 0) in vec3 viewPosition;
layout(location = 1) in vec3 viewNormal;
layout(location = 2) in vec2 textureCoordinate;
layout(set = 0, binding = 1) uniform texture2D checkerboard;
layout(set = 0, binding = 2) uniform sampler checkerboardSampler;
layout(location = 0) out vec4 outputColor;

void main()
{
	vec3 albedo = texture(sampler2D(checkerboard, checkerboardSampler), textureCoordinate).rgb;
	vec3 n = normalize(viewNormal);
	// Directional light from the upper left, in front of the objects.
	vec3 l = normalize(vec3(-0.5, -0.6, -0.65));
	// The camera sits at the view space origin.
	vec3 v = normalize(-viewPosition);
	float diffuse = max(dot(n, l), 0.0);
	float specular = diffuse > 0.0 ? pow(max(dot(reflect(-l, n), v), 0.0), 32.0) : 0.0;
	outputColor = vec4(albedo * (0.15 + 0.85 * diffuse) + vec3(0.4 * specular), 1.0);
}
