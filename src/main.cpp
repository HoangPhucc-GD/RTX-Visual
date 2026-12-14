#include <Geode/Geode.hpp>
#ifdef GEODE_IS_WINDOWS
#include <Geode/modify/CCEGLView.hpp>
#else
#include <Geode/modify/CCDirector.hpp>
#endif

using namespace geode::prelude;

static const char* VERT = R"(
attribute vec4 a_position;
attribute vec2 a_texCoord;
varying vec2 v_uv;
void main() {
    gl_Position = a_position;
    v_uv = a_texCoord;
}
)";

static const char* FRAG = R"(
#ifdef GL_ES
precision mediump float;
#define SAMPLES 20
#else
#define SAMPLES 40
#endif
varying vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_radius;
uniform float u_bloom;
uniform float u_threshold;
uniform float u_saturation;
uniform float u_contrast;
uniform float u_vignette;
uniform float u_chroma;

void main() {
    vec2 dir = v_uv - 0.5;
    vec2 off = dir * u_chroma * 0.01;
    vec3 col = vec3(
        texture2D(u_tex, v_uv + off).r,
        texture2D(u_tex, v_uv).g,
        texture2D(u_tex, v_uv - off).b
    );

    // Bloom: lay mau theo hinh xoan oc
    vec3 glow = vec3(0.0);
    float total = 0.0;
    for (int i = 0; i < SAMPLES; i++) {
        float t = (float(i) + 0.5) / float(SAMPLES);
        float a = float(i) * 2.39996;
        vec2 p = vec2(cos(a), sin(a)) * sqrt(t) * u_radius;
        vec3 s = texture2D(u_tex, v_uv + p).rgb;
        float luma = dot(s, vec3(0.299, 0.587, 0.114));
        float bright = mix(luma, max(s.r, max(s.g, s.b)), 0.5);
        float w = 1.0 - t * 0.8;
        glow += s * smoothstep(u_threshold, 1.0, bright) * w;
        total += w;
    }
    glow = clamp(glow / total * u_bloom * 1.8, 0.0, 1.0);
    col = 1.0 - (1.0 - col) * (1.0 - glow);

    float gray = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = mix(vec3(gray), col, u_saturation);
    col = (col - 0.5) * u_contrast + 0.5;
    col *= 1.0 - u_vignette * smoothstep(0.35, 0.75, length(dir));

    gl_FragColor = vec4(clamp(col, 0.0, 1.0), 1.0);
}
)";

static CCGLProgram* s_program = nullptr;
static GLuint s_texture = 0;
static int s_width = 0;
static int s_height = 0;
static bool s_failed = false;

static bool ensureProgram() {
    if (s_failed) return false;
    // Tao lai neu GL context bi reset (vd: doi fullscreen)
    if (s_program && glIsProgram(s_program->getProgram())) return true;

    s_program = new CCGLProgram();
    s_program->initWithVertexShaderByteArray(VERT, FRAG);
    s_program->addAttribute("a_position", kCCVertexAttrib_Position);
    s_program->addAttribute("a_texCoord", kCCVertexAttrib_TexCoords);
    s_program->link();

    GLint ok = GL_FALSE;
    glGetProgramiv(s_program->getProgram(), GL_LINK_STATUS, &ok);
    if (!ok) {
        log::error("Khong bien dich duoc shader");
        s_failed = true;
        return false;
    }
    return true;
}

static float readSetting(char const* key) {
    return static_cast<float>(Mod::get()->getSettingValue<double>(key));
}

static void applyShader() {
    if (!Mod::get()->getSettingValue<bool>("enabled")) return;
    if (Mod::get()->getSettingValue<bool>("levels-only") && !PlayLayer::get()) return;

    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0 || !ensureProgram()) return;

    // Luu trang thai GL de tra lai sau khi ve
    GLint oldTexture = 0, oldBuffer = 0, oldUnit = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &oldUnit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &oldTexture);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &oldBuffer);
    GLboolean blend = glIsEnabled(GL_BLEND);
    GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);

    if (!s_texture || !glIsTexture(s_texture)) {
        glGenTextures(1, &s_texture);
        s_width = s_height = 0;
    }
    glBindTexture(GL_TEXTURE_2D, s_texture);
    if (s_width != vp[2] || s_height != vp[3]) {
        s_width = vp[2];
        s_height = vp[3];
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, s_width, s_height, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    // Chup khung hinh hien tai
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], s_width, s_height);

    s_program->use();
    auto id = s_program->getProgram();
    auto set = [id](char const* name, float value) {
        glUniform1f(glGetUniformLocation(id, name), value);
    };
    float radius = 0.035f;
    glUniform2f(glGetUniformLocation(id, "u_radius"), radius * s_height / s_width, radius);
    set("u_bloom", readSetting("bloom"));
    set("u_threshold", readSetting("threshold"));
    set("u_saturation", readSetting("saturation"));
    set("u_contrast", readSetting("contrast"));
    set("u_vignette", readSetting("vignette"));
    set("u_chroma", readSetting("chroma"));

    static const GLfloat pos[] = { -1, -1,  1, -1,  -1, 1,  1, 1 };
    static const GLfloat uv[]  = {  0,  0,  1,  0,   0, 1,  1, 1 };

    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    ccGLEnableVertexAttribs(kCCVertexAttribFlag_Position | kCCVertexAttribFlag_TexCoords);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE, 0, pos);
    glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE, 0, uv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (blend) glEnable(GL_BLEND);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    glBindBuffer(GL_ARRAY_BUFFER, oldBuffer);
    glBindTexture(GL_TEXTURE_2D, oldTexture);
    glActiveTexture(oldUnit);
}

#ifdef GEODE_IS_WINDOWS
class $modify(CCEGLView) {
    void swapBuffers() {
        applyShader();
        CCEGLView::swapBuffers();
    }
};
#else
// Android: ve shader sau khi game ve xong khung hinh
class $modify(CCDirector) {
    void drawScene() {
        CCDirector::drawScene();
        applyShader();
    }
};
#endif
