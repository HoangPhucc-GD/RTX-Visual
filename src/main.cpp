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

// Extract bright areas
static const char* BRIGHT = R"(
#ifdef GL_ES
precision mediump float;
#endif
varying vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_step;
uniform float u_threshold;
void main() {
    vec3 c = (texture2D(u_tex, v_uv + u_step).rgb
            + texture2D(u_tex, v_uv - u_step).rgb
            + texture2D(u_tex, v_uv + vec2(u_step.x, -u_step.y)).rgb
            + texture2D(u_tex, v_uv + vec2(-u_step.x, u_step.y)).rgb) * 0.25;
    float luma = dot(c, vec3(0.299, 0.587, 0.114));
    float bright = mix(luma, max(c.r, max(c.g, c.b)), 0.5);
    gl_FragColor = vec4(c * smoothstep(u_threshold, u_threshold + 0.25, bright), 1.0);
}
)";

// One-direction Gaussian blur
static const char* BLUR = R"(
#ifdef GL_ES
precision mediump float;
#endif
varying vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_step;
void main() {
    vec3 c = texture2D(u_tex, v_uv).rgb * 0.227027;
    c += (texture2D(u_tex, v_uv + u_step * 1.384615).rgb
        + texture2D(u_tex, v_uv - u_step * 1.384615).rgb) * 0.316216;
    c += (texture2D(u_tex, v_uv + u_step * 3.230769).rgb
        + texture2D(u_tex, v_uv - u_step * 3.230769).rgb) * 0.070270;
    gl_FragColor = vec4(c, 1.0);
}
)";

// Combine scene + glow + light rays + color grading
static const char* COMPOSITE = R"(
#ifdef GL_ES
precision mediump float;
#endif
varying vec2 v_uv;
uniform sampler2D u_tex;
uniform sampler2D u_b0;
uniform sampler2D u_b1;
uniform sampler2D u_b2;
uniform float u_bloom;
uniform float u_dark;
uniform float u_rays;
uniform float u_saturation;
uniform float u_contrast;
uniform float u_vignette;
uniform float u_chroma;
uniform float u_compare;
uniform float u_antiflash;
uniform sampler2D u_avg;
uniform float u_smart;
uniform float u_smartmin;

void main() {
    vec2 dir = v_uv - 0.5;
    vec2 off = dir * u_chroma * 0.01;
    vec3 col = vec3(
        texture2D(u_tex, v_uv + off).r,
        texture2D(u_tex, v_uv).g,
        texture2D(u_tex, v_uv - off).b
    );
    col = mix(col, col * col, u_dark);

    vec3 glow = texture2D(u_b0, v_uv).rgb * 0.6
              + texture2D(u_b1, v_uv).rgb * 0.9
              + texture2D(u_b2, v_uv).rgb * 1.2;

    vec2 delta = (v_uv - vec2(0.5, 0.65)) * (0.7 / 24.0);
    vec2 p = v_uv;
    vec3 rays = vec3(0.0);
    float decay = 1.0;
    for (int i = 0; i < 24; i++) {
        p -= delta;
        rays += texture2D(u_b0, p).rgb * decay;
        decay *= 0.93;
    }

    // Anti-flash: weaken the glow when most of the screen is bright
    vec3 spots = texture2D(u_b2, vec2(0.5)).rgb
               + texture2D(u_b2, vec2(0.2, 0.2)).rgb
               + texture2D(u_b2, vec2(0.8, 0.2)).rgb
               + texture2D(u_b2, vec2(0.2, 0.8)).rgb
               + texture2D(u_b2, vec2(0.8, 0.8)).rgb;
    float avg = dot(spots, vec3(0.2126, 0.7152, 0.0722)) / 5.0;
    float calm = 1.0 - u_antiflash * smoothstep(0.35, 0.8, avg);

    // Smart mode: measure how much of the screen is bright enough to glow.
    // Dark screens get more effect, screens full of bright blocks get less.
    float screen = dot(texture2D(u_avg, vec2(0.5)).rgb, vec3(0.2126, 0.7152, 0.0722)) / 6.0;
    float bright = smoothstep(0.02, 0.14, screen);
    float aim = mix(1.4, u_smartmin, bright);
    float smart = mix(1.0, aim, u_smart);
    float cut = u_smart * bright;

    glow = (glow * u_bloom + rays * (u_rays / 12.0)) * smart;
    glow /= (1.0 + glow * 0.5); // soft limit so the glow never blows out
    col += glow * calm * (1.0 - col * 0.5);

    float gray = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = mix(vec3(gray), col, u_saturation);
    col = (col - 0.5) * mix(u_contrast, 1.0, cut * 0.4) + 0.5;
    col *= 1.0 - 0.06 * cut; // bright screens: pull the image down very slightly
    col *= 1.0 - u_vignette * smoothstep(0.35, 0.75, length(dir));

    // Compare mode: left half is the original
    if (u_compare > 0.5) {
        if (v_uv.x < 0.5) col = texture2D(u_tex, v_uv).rgb;
        if (abs(v_uv.x - 0.5) < 0.0015) col = vec3(1.0);
        // Bar at the top: length = how much of the screen is bright, red = effect reduced, green = effect boosted
        if (v_uv.y > 0.96) {
            if (v_uv.x < 0.5) col = vec3(0.1);
            if (v_uv.x < clamp(screen * 3.0, 0.0, 1.0) * 0.5) col = smart < 0.999 ? vec3(1.0, 0.25, 0.25) : vec3(0.25, 1.0, 0.35);
        }
    }
    gl_FragColor = vec4(clamp(col, 0.0, 1.0), 1.0);
}
)";

// Average of the bright areas, step 1: bright texture -> 16x16
static const char* AVG1 = R"(
#ifdef GL_ES
precision highp float;
#endif
varying vec2 v_uv;
uniform sampler2D u_tex;
void main() {
    vec3 sum = vec3(0.0);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            vec2 o = (vec2(float(x), float(y)) + 0.5) / 8.0 - 0.5;
            sum += texture2D(u_tex, v_uv + o / 16.0).rgb;
        }
    }
    gl_FragColor = vec4(sum / 64.0, 1.0);
}
)";

// Average of the bright areas, step 2: 16x16 -> 1x1, smoothed over time
static const char* AVG2 = R"(
#ifdef GL_ES
precision highp float;
#endif
varying vec2 v_uv;
uniform sampler2D u_tex;
uniform sampler2D u_prev;
uniform float u_rate;
void main() {
    vec3 sum = vec3(0.0);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            sum += texture2D(u_tex, (vec2(float(x), float(y)) * 2.0 + 1.0) / 16.0).rgb;
        }
    }
    vec3 prev = texture2D(u_prev, vec2(0.5)).rgb;
    // Stored x6 for precision (the values are small); the composite shader divides by 6 again
    gl_FragColor = vec4(mix(prev, sum / 64.0 * 6.0, u_rate), 1.0);
}
)";

struct BloomTarget {
    GLuint tex = 0;
    GLuint fbo = 0;
    int w = 0;
    int h = 0;
};

static CCGLProgram* s_bright = nullptr;
static CCGLProgram* s_blur = nullptr;
static CCGLProgram* s_composite = nullptr;
static CCGLProgram* s_avg1 = nullptr;
static CCGLProgram* s_avg2 = nullptr;
static BloomTarget s_levels[3][2];
static BloomTarget s_avgSmall;
static BloomTarget s_avgPair[2];
static int s_avgIndex = 0;
static bool s_avgReady = false;
static GLuint s_scene = 0;
static int s_width = 0;
static int s_height = 0;
static bool s_failed = false;

static CCGLProgram* makeProgram(char const* frag) {
    auto program = new CCGLProgram();
    program->initWithVertexShaderByteArray(VERT, frag);
    program->addAttribute("a_position", kCCVertexAttrib_Position);
    program->addAttribute("a_texCoord", kCCVertexAttrib_TexCoords);
    program->link();
    GLint ok = GL_FALSE;
    glGetProgramiv(program->getProgram(), GL_LINK_STATUS, &ok);
    return ok ? program : nullptr;
}

static bool ensurePrograms() {
    if (s_composite && glIsProgram(s_composite->getProgram())) return true;

    // New GL context: recreate everything
    s_bright = makeProgram(BRIGHT);
    s_blur = makeProgram(BLUR);
    s_composite = makeProgram(COMPOSITE);
    s_avg1 = makeProgram(AVG1);
    s_avg2 = makeProgram(AVG2);
    s_scene = 0;
    for (auto& level : s_levels) {
        for (auto& target : level) target = BloomTarget{};
    }
    s_avgSmall = BloomTarget{};
    for (auto& target : s_avgPair) target = BloomTarget{};
    s_avgReady = false;
    if (!s_bright || !s_blur || !s_composite || !s_avg1 || !s_avg2) {
        log::error("Failed to compile shaders");
        s_failed = true;
        return false;
    }
    return true;
}

static void makeTexture(GLuint& tex, GLenum format, int w, int h) {
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static bool makeTarget(BloomTarget& target, int w, int h) {
    target.w = w;
    target.h = h;
    makeTexture(target.tex, GL_RGBA, w, h);
    glGenFramebuffers(1, &target.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        log::error("Failed to create framebuffer");
        s_failed = true;
        return false;
    }
    return true;
}

static void freeTarget(BloomTarget& target) {
    glDeleteTextures(1, &target.tex);
    glDeleteFramebuffers(1, &target.fbo);
    target = BloomTarget{};
}

static bool ensureTargets(int width, int height) {
    if (s_scene && s_width == width && s_height == height) return true;

    if (s_scene) {
        glDeleteTextures(1, &s_scene);
        for (auto& level : s_levels) {
            for (auto& target : level) freeTarget(target);
        }
        freeTarget(s_avgSmall);
        for (auto& target : s_avgPair) freeTarget(target);
    }
    s_width = width;
    s_height = height;
    s_avgIndex = 0;
    s_avgReady = false;
    makeTexture(s_scene, GL_RGB, width, height);

    for (int i = 0; i < 3; i++) {
        int h = 270 >> i;
        for (auto& target : s_levels[i]) {
            if (!makeTarget(target, std::max(1, h * width / height), h)) return false;
        }
    }
    if (!makeTarget(s_avgSmall, 16, 16)) return false;
    for (auto& target : s_avgPair) {
        if (!makeTarget(target, 1, 1)) return false;
    }
    return true;
}

static float readSetting(char const* key) {
    return static_cast<float>(Mod::get()->getSettingValue<double>(key));
}

static void setFloat(CCGLProgram* program, char const* name, float value) {
    glUniform1f(glGetUniformLocation(program->getProgram(), name), value);
}

// One pass: read source, draw into target
static void pass(CCGLProgram* program, GLuint source, BloomTarget const& target, float stepX, float stepY) {
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glViewport(0, 0, target.w, target.h);
    glBindTexture(GL_TEXTURE_2D, source);
    glUniform2f(glGetUniformLocation(program->getProgram(), "u_step"), stepX, stepY);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void applyShader() {
    if (s_failed || !Mod::get()->getSettingValue<bool>("enabled")) return;
    if (Mod::get()->getSettingValue<bool>("levels-only") && !PlayLayer::get()) return;

    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0 || !ensurePrograms()) return;

    // Save GL state so it can be restored
    GLint oldFbo = 0, oldBuffer = 0, oldUnit = 0;
    GLint oldTextures[5] = {};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldFbo);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &oldBuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &oldUnit);
    for (int i = 0; i < 5; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &oldTextures[i]);
    }
    GLboolean blend = glIsEnabled(GL_BLEND);
    GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0);

    if (ensureTargets(vp[2], vp[3])) {
        // Capture the current frame
        glBindFramebuffer(GL_FRAMEBUFFER, oldFbo);
        glBindTexture(GL_TEXTURE_2D, s_scene);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);

        static const GLfloat pos[] = { -1, -1,  1, -1,  -1, 1,  1, 1 };
        static const GLfloat uv[]  = {  0,  0,  1,  0,   0, 1,  1, 1 };
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        ccGLEnableVertexAttribs(kCCVertexAttribFlag_Position | kCCVertexAttribFlag_TexCoords);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE, 0, pos);
        glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE, 0, uv);

        bool smart = Mod::get()->getSettingValue<bool>("smart-mode");

        auto& first = s_levels[0][0];
        s_bright->use();
        setFloat(s_bright, "u_threshold", readSetting("glow-threshold"));
        pass(s_bright, s_scene, first, 0.25f / first.w, 0.25f / first.h);

        if (smart) {
            // Measure how much of the screen is bright enough to glow (smoothed over time)
            s_avg1->use();
            pass(s_avg1, first.tex, s_avgSmall, 0.f, 0.f);
            s_avg2->use();
            auto& prev = s_avgPair[s_avgIndex];
            auto& next = s_avgPair[1 - s_avgIndex];
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, prev.tex);
            glActiveTexture(GL_TEXTURE0);
            glUniform1i(glGetUniformLocation(s_avg2->getProgram(), "u_prev"), 1);
            setFloat(s_avg2, "u_rate", s_avgReady ? 0.06f : 1.f);
            pass(s_avg2, s_avgSmall.tex, next, 0.f, 0.f);
            s_avgIndex = 1 - s_avgIndex;
            s_avgReady = true;
        } else {
            s_avgReady = false;
        }

        s_blur->use();
        GLuint source = first.tex;
        for (auto& level : s_levels) {
            pass(s_blur, source, level[1], 1.f / level[1].w, 0.f);
            pass(s_blur, level[1].tex, level[0], 0.f, 1.f / level[0].h);
            source = level[0].tex;
        }

        glBindFramebuffer(GL_FRAMEBUFFER, oldFbo);
        glViewport(vp[0], vp[1], vp[2], vp[3]);
        s_composite->use();
        auto id = s_composite->getProgram();
        char const* names[] = { "u_b0", "u_b1", "u_b2" };
        for (int i = 0; i < 3; i++) {
            glActiveTexture(GL_TEXTURE1 + i);
            glBindTexture(GL_TEXTURE_2D, s_levels[i][0].tex);
            glUniform1i(glGetUniformLocation(id, names[i]), i + 1);
        }
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, s_avgPair[s_avgIndex].tex);
        glUniform1i(glGetUniformLocation(id, "u_avg"), 4);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, s_scene);
        setFloat(s_composite, "u_bloom", readSetting("glow-amount"));
        setFloat(s_composite, "u_dark", readSetting("darkness"));
        setFloat(s_composite, "u_rays", readSetting("ray-amount"));
        setFloat(s_composite, "u_saturation", readSetting("saturation"));
        setFloat(s_composite, "u_contrast", readSetting("contrast"));
        setFloat(s_composite, "u_vignette", readSetting("vignette"));
        setFloat(s_composite, "u_chroma", readSetting("chroma"));
        setFloat(s_composite, "u_antiflash", Mod::get()->getSettingValue<bool>("anti-flash") ? 1.f : 0.f);
        setFloat(s_composite, "u_smart", smart ? readSetting("smart-strength") : 0.f);
        setFloat(s_composite, "u_smartmin", readSetting("smart-min"));
        setFloat(s_composite, "u_compare", Mod::get()->getSettingValue<bool>("compare") ? 1.f : 0.f);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // Restore GL state
    glBindFramebuffer(GL_FRAMEBUFFER, oldFbo);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    for (int i = 0; i < 5; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, oldTextures[i]);
    }
    glActiveTexture(oldUnit);
    glBindBuffer(GL_ARRAY_BUFFER, oldBuffer);
    if (blend) glEnable(GL_BLEND);
    if (scissor) glEnable(GL_SCISSOR_TEST);
}

#ifdef GEODE_IS_WINDOWS
class $modify(CCEGLView) {
    void swapBuffers() {
        applyShader();
        CCEGLView::swapBuffers();
    }
};
#else
// Android: apply the shader after the game draws the frame
class $modify(CCDirector) {
    void drawScene() {
        CCDirector::drawScene();
        applyShader();
    }
};
#endif
