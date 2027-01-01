#version 450
layout(set = 0, binding = 0) uniform Input { float value; } inputValue;
layout(location = 0) out vec4 color;
void main()
{
    color = vec4(inputValue.value, 0, 0, 1);
}
