#include "Exporter.hpp"
#include "AudioRecorder.hpp"
#include "Bot.hpp"
#include <asp/fs/fs.hpp>

using namespace geode::prelude;

#ifndef GL_BGRA
    #define GL_BGRA 0x80E1
#endif
#ifndef GL_RGBA8
    #define GL_RGBA8 0x8058
#endif
#ifndef GL_DEPTH24_STENCIL8
    #define GL_DEPTH24_STENCIL8 0x88F0
#endif

using Clock = std::chrono::steady_clock;

static void notify(std::string const& text, NotificationIcon icon) {
    Notification::create(text, icon, 4.f)->show();
}

static EndLevelLayer* findEndLayer(CCNode* node, int depth = 0) {
    if (!node || depth > 3) return nullptr;
    if (auto layer = typeinfo_cast<EndLevelLayer*>(node)) return layer;
    for (auto child : CCArrayExt<CCNode*>(node->getChildren())) {
        if (auto layer = findEndLayer(child, depth + 1)) return layer;
    }
    return nullptr;
}

Exporter& Exporter::get() {
    static Exporter instance;
    return instance;
}

std::string Exporter::statusText() const {
    auto layer = PlayLayer::get();
    float percent = layer ? layer->getCurrentPercent() : 0.f;
    switch (m_phase) {
        case Phase::Audio: return fmt::format("EXPORT 1/2  sound  {:.0f}%", percent);
        case Phase::Video: return fmt::format("EXPORT 2/2  video  {:.1f}%  ({} frames)", percent, m_frames);
        case Phase::Idle: return "";
        default: return "EXPORT  starting...";
    }
}

// ---------------------------------------------------------------- Début

void Exporter::start() {
    auto layer = PlayLayer::get();
    if (this->isActive() || !layer) return;
#ifndef GEODE_IS_WINDOWS
    notify("MP4 export only works on Windows", NotificationIcon::Error);
    return;
#endif
    if (layer->m_hasCompletedLevel || layer->m_player1->m_isDead) {
        notify("Restart the level first", NotificationIcon::Info);
        return;
    }

    auto mod = Mod::get();
    m_video = {};
    m_video.ffmpeg = ffmpeg::find(mod->getSettingValue<asp::fs::Path>("ffmpeg-path").string());
    if (m_video.ffmpeg.empty()) {
        notify("FFmpeg not found: install it or set its path in the settings", NotificationIcon::Error);
        return;
    }

    auto folder = mod->getSettingValue<asp::fs::Path>("export-folder");
    if (auto res = file::createDirectoryAll(folder); !res) {
        log::error("Unable to create {}: {}", folder.string(), res.unwrapErr());
        notify("Unable to create the video folder", NotificationIcon::Error);
        return;
    }

    auto winSize = CCDirector::get()->getWinSize();
    m_video.height = static_cast<int>(mod->getSettingValue<int64_t>("export-height")) / 2 * 2;
    m_video.width = static_cast<int>(std::round(m_video.height * winSize.width / winSize.height / 2.f)) * 2;
    m_video.fps = static_cast<int>(mod->getSettingValue<int64_t>("export-fps"));
    m_video.quality = static_cast<int>(mod->getSettingValue<int64_t>("export-quality"));

    auto base = fmt::format(
        "{} {}p{}", Macro::safeName(layer->m_level->m_levelName), m_video.height, m_video.fps
    );
    auto finalPath = folder / (base + ".mp4");
    for (int i = 2; finalPath.exists(); i++) {
        finalPath = folder / fmt::format("{} ({}).mp4", base, i);
    }
    m_finalPath = finalPath.string();
    m_video.output = m_finalPath + ".video.mp4";
    m_audioPath = m_finalPath + ".wav";
    m_video.log = (folder / "ffmpeg-log.txt").string();
    (void)asp::fs::removeFile(m_video.log);

    std::vector<std::string> codecs;
    auto encoder = mod->getSettingValue<std::string>("export-encoder");
    if (encoder == "GPU H.265") codecs = { "hevc_nvenc", "hevc_amf" };
    else if (encoder == "CPU H.264") codecs = { "libx264" };
    else if (encoder == "GPU H.264") codecs = { "h264_nvenc", "h264_amf" };
    else codecs = { "h264_nvenc", "hevc_nvenc", "h264_amf", "hevc_amf", "libx264" };
    m_video.codec = ffmpeg::pickCodec(m_video.ffmpeg, codecs, m_video.width, m_video.height, m_video.fps, m_video.log);
    if (m_video.codec.empty()) {
        notify("No encoder supports this size (see ffmpeg-log.txt)", NotificationIcon::Error);
        return;
    }
    if (!this->createBuffers()) {
        this->deleteBuffers();
        notify("Your GPU refused this resolution", NotificationIcon::Error);
        return;
    }
    if (!Bot::get().startPlayback()) {
        this->deleteBuffers();
        return;
    }

    log::info("Export {}x{} {} fps, codec {}, to {}", m_video.width, m_video.height, m_video.fps, m_video.codec, m_finalPath);
    m_pulses.clear();
    m_frames = 0;
    m_endTimer = -1.0;
    m_waited = 0.0;
    m_replayPressed = true;  // startPlayback a déjà demandé un redémarrage
    m_lastTime = Clock::now();
    m_phase = Phase::WaitAudio;
}

bool Exporter::createBuffers() {
    GLint maxSize = 0, oldFramebuffer = 0, oldRenderbuffer = 0;
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxSize);
    if (m_video.width > maxSize || m_video.height > maxSize) return false;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldFramebuffer);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &oldRenderbuffer);

    glGenFramebuffers(1, &m_framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glGenRenderbuffers(1, &m_colorBuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, m_colorBuffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, m_video.width, m_video.height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_colorBuffer);
    glGenRenderbuffers(1, &m_depthBuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, m_depthBuffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, m_video.width, m_video.height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_depthBuffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_depthBuffer);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glBindRenderbuffer(GL_RENDERBUFFER, oldRenderbuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, oldFramebuffer);
    return ok;
}

void Exporter::deleteBuffers() {
    if (m_framebuffer) glDeleteFramebuffers(1, &m_framebuffer);
    if (m_colorBuffer) glDeleteRenderbuffers(1, &m_colorBuffer);
    if (m_depthBuffer) glDeleteRenderbuffers(1, &m_depthBuffer);
    m_framebuffer = m_colorBuffer = m_depthBuffer = 0;
}

// ---------------------------------------------------------------- Boucle

// Remplace le temps du jeu : réel pendant le son, fixe pendant l'image.
void Exporter::runFrame(std::function<void(float)> const& updateGame) {
    auto start = Clock::now();
    float realDt = std::min(std::chrono::duration<float>(start - m_lastTime).count(), 0.1f);
    m_lastTime = start;

    if (!this->isVideoPass()) {
        updateGame(realDt);
        this->tick(realDt);
        return;
    }

    float step = 1.f / m_video.fps;
    // En attendant le redémarrage, le temps passe normalement.
    int waitingSteps = std::max(1, static_cast<int>(realDt / step));
    while (this->isVideoPass()) {
        updateGame(step);
        if (m_phase == Phase::Video) this->captureFrame();
        if (this->isVideoPass()) this->tick(step);
        if (m_phase == Phase::WaitVideo && --waitingSteps <= 0) break;
        // Plusieurs images par affichage : l'export n'est pas limité par l'écran.
        if (Clock::now() - start > std::chrono::milliseconds(50)) break;
    }
}

void Exporter::tick(float dt) {
    if (m_phase == Phase::WaitAudio || m_phase == Phase::WaitVideo) {
        this->waitForRestart(dt);
        return;
    }
    if (m_endTimer < 0.0) return;
    m_endTimer -= dt;
    if (m_endTimer > 0.0) return;
    m_endTimer = -1.0;
    if (m_phase == Phase::Audio) this->finishAudio();
    else if (m_phase == Phase::Video) this->finishVideo();
}

void Exporter::waitForRestart(float dt) {
    m_waited += dt;
    if (!m_replayPressed) {
        // Même effet que le bouton "rejouer" de l'écran de fin
        if (auto endLayer = findEndLayer(CCDirector::get()->getRunningScene())) {
            m_replayPressed = true;
            m_waited = 0.0;
            endLayer->onReplay(nullptr);
            return;
        }
    }
    if (m_waited > 10.0) this->cancel("the level did not restart");
}

void Exporter::onReset(PlayLayer* layer) {
    switch (m_phase) {
        case Phase::WaitAudio:
            if (!audio_recorder::start()) return this->cancel("unable to record the sound");
            m_phase = Phase::Audio;
            break;
        case Phase::WaitVideo:
            if (!m_encoder.start(m_video)) return this->cancel("unable to start FFmpeg");
            m_phase = Phase::Video;
            break;
        case Phase::Audio:
        case Phase::Video:
            this->cancel("the level restarted");
            break;
        default: break;
    }
}

void Exporter::onComplete() {
    if (m_phase != Phase::Audio && m_phase != Phase::Video) return;
    m_endTimer = std::max(0.05, Mod::get()->getSettingValue<double>("export-end"));
}

void Exporter::finishAudio() {
    if (!audio_recorder::stop(m_audioPath)) return this->cancel("no sound was recorded");
    m_phase = Phase::WaitVideo;
    m_waited = 0.0;
    m_replayPressed = false;
    this->muteGame(true);  // au ralenti, la musique n'aurait aucun sens
}

void Exporter::finishVideo() {
    bool ok = m_encoder.finish();
    double seconds = static_cast<double>(m_frames) / m_video.fps;
    auto video = m_video;
    auto audio = m_audioPath;
    auto output = m_finalPath;
    this->end();
    if (!ok) {
        notify("Export failed (see ffmpeg-log.txt)", NotificationIcon::Error);
        return;
    }
    notify("Adding the sound...", NotificationIcon::Info);
    std::thread([=] {
        bool done = ffmpeg::mux(video.ffmpeg, video.output, audio, seconds, output, video.log);
        if (done) {
            (void)asp::fs::removeFile(video.output);
            (void)asp::fs::removeFile(audio);
        }
        queueInMainThread([done, output] {
            log::info("Export {}: {}", done ? "done" : "failed", output);
            if (done) notify("Video exported!", NotificationIcon::Success);
            else notify("Unable to add the sound (see ffmpeg-log.txt)", NotificationIcon::Error);
        });
    }).detach();
}

void Exporter::end() {
    m_phase = Phase::Idle;
    m_pulses.clear();
    this->deleteBuffers();
    this->muteGame(false);
    auto layer = PlayLayer::get();
    Bot::get().stop(layer && !layer->m_hasCompletedLevel);
}

void Exporter::cancel(std::string const& reason) {
    if (!this->isActive()) return;
    log::warn("Export cancelled: {}", reason);
    audio_recorder::cancel();
    m_encoder.abort();
    this->end();
    notify(fmt::format("Export cancelled: {}", reason), NotificationIcon::Error);
}

void Exporter::muteGame(bool mute) {
    auto engine = FMODAudioEngine::sharedEngine();
    FMOD::ChannelGroup* master = nullptr;
    if (engine && engine->m_system && engine->m_system->getMasterChannelGroup(&master) == FMOD_OK) {
        master->setMute(mute);
    }
}

// Les objets qui pulsent suivent le volume de la musique en direct. On note leurs
// valeurs pendant le passage son, et on les rejoue pendant le passage image.
void Exporter::onMusicPulse(FMODAudioEngine* engine) {
    auto layer = PlayLayer::get();
    if (!layer) return;
    uint32_t frame = layer->m_gameState.m_currentProgress;
    if (m_phase == Phase::Audio) {
        m_pulses.push_back({ frame, { engine->m_pulse1, engine->m_pulse2, engine->m_pulse3 } });
    }
    else if (m_phase == Phase::Video && !m_pulses.empty()) {
        auto it = std::lower_bound(m_pulses.begin(), m_pulses.end(), frame, [](Pulse const& p, uint32_t f) { return p.frame < f; });
        if (it == m_pulses.end()) --it;
        engine->m_pulse1 = it->values[0];
        engine->m_pulse2 = it->values[1];
        engine->m_pulse3 = it->values[2];
    }
}

// Redessine la scène en pleine résolution dans notre framebuffer, puis la lit.
void Exporter::captureFrame() {
    auto director = CCDirector::get();
    auto scene = director->getRunningScene();
    auto view = director->getOpenGLView();
    if (!scene || !view) return;

    auto winSize = director->getWinSize();
    float oldScaleX = view->m_fScaleX, oldScaleY = view->m_fScaleY;
    auto oldViewport = view->m_obViewPortRect;
    GLint oldFramebuffer = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldFramebuffer);
    if (m_statusNode) m_statusNode->setVisible(false);

    // Le jeu croit que la fenêtre fait la taille de la vidéo le temps du dessin.
    view->m_fScaleX = m_video.width / winSize.width;
    view->m_fScaleY = m_video.height / winSize.height;
    view->m_obViewPortRect = CCRect(0.f, 0.f, m_video.width, m_video.height);
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    kmGLMatrixMode(KM_GL_PROJECTION);
    kmGLPushMatrix();
    kmGLMatrixMode(KM_GL_MODELVIEW);
    kmGLPushMatrix();
    director->setProjection(director->getProjection());

    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    scene->visit();

    auto buffer = m_encoder.takeBuffer();
    glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, m_video.width, m_video.height, GL_BGRA, GL_UNSIGNED_BYTE, buffer.data());

    glBindFramebuffer(GL_FRAMEBUFFER, oldFramebuffer);
    view->m_fScaleX = oldScaleX;
    view->m_fScaleY = oldScaleY;
    view->m_obViewPortRect = oldViewport;
    director->setProjection(director->getProjection());
    kmGLMatrixMode(KM_GL_PROJECTION);
    kmGLPopMatrix();
    kmGLMatrixMode(KM_GL_MODELVIEW);
    kmGLPopMatrix();
    if (m_statusNode) m_statusNode->setVisible(true);

    m_frames++;
    if (!m_encoder.push(std::move(buffer))) this->cancel("FFmpeg stopped (see ffmpeg-log.txt)");
}
