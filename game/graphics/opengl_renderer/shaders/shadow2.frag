#version 410 core

out vec4 color;
uniform vec4 shadow_color;

void main() {
  color = 0.5 * shadow_color;
}
