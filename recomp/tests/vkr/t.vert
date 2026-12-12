#version 330
uniform vec4 _mvp[4];
uniform vec4 _offset;
in vec4 ATTR0;
in vec4 ATTR3;
in vec2 ATTR8;
in vec4 ATTR12;
out vec4 cg_TexCoord0;
out vec4 cg_Color;
void main() {
  vec4 p = vec4(ATTR0.xyz + _offset.xyz + ATTR12.xyz, 1.0);
  gl_Position = vec4(dot(_mvp[0], p), dot(_mvp[1], p), dot(_mvp[2], p), dot(_mvp[3], p));
  cg_TexCoord0 = vec4(ATTR8, 0.0, 1.0);
  cg_Color = ATTR3;
}
