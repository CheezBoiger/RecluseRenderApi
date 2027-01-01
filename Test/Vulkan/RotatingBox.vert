#version 450
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 color;
layout(set = 0, binding = 0) uniform Rotation { vec4 parameters; } rotation;
layout(location = 0) out vec3 vertexColor;

void main()
{
	float c = rotation.parameters.x;
	float s = rotation.parameters.y;
	vec3 p = vec3(c * position.x + s * position.z, position.y,
				  -s * position.x + c * position.z) * 0.7;
	p = vec3(p.x, 0.9063 * p.y - 0.4226 * p.z,
			 0.4226 * p.y + 0.9063 * p.z);
	float w = p.z + 3.0;
	gl_Position = vec4(p.x * 1.8 / rotation.parameters.z, p.y * 1.8,
					   0.95 * w - 0.1, w);
	vertexColor = color;
}
