#pragma once
#include "Encoder.hpp"
#include <Geode/Geode.hpp>
#include <chrono>

// Exporte la run du niveau en MP4, en deux passages :
//  1. le son, à vitesse normale ;
//  2. l'image, une par une, aussi lentement qu'il le faut.
class Exporter {
public:
    static Exporter& get();

    bool isActive() const { return m_phase != Phase::Idle; }
    // Pendant le passage image, le temps du jeu avance image par image.
    bool isVideoPass() const { return m_phase == Phase::WaitVideo || m_phase == Phase::Video; }
    std::string statusText() const;

    void start();
    void cancel(std::string const& reason);

    // Appelées par les hooks
    void runFrame(std::function<void(float)> const& updateGame);
    void onReset(PlayLayer* layer);
    void onComplete();
    void onMusicPulse(FMODAudioEngine* engine);
    void registerStatusNode(cocos2d::CCNode* node) { m_statusNode = node; }

private:
    enum class Phase { Idle, WaitAudio, Audio, WaitVideo, Video };
    struct Pulse {
        uint32_t frame;
        float values[3];
    };

    Phase m_phase = Phase::Idle;
    VideoConfig m_video;
    VideoEncoder m_encoder;
    std::string m_audioPath;
    std::string m_finalPath;
    std::vector<Pulse> m_pulses;
    cocos2d::CCNode* m_statusNode = nullptr;
    std::chrono::steady_clock::time_point m_lastTime;
    double m_waited = 0.0;
    double m_endTimer = -1.0;
    uint64_t m_frames = 0;
    bool m_replayPressed = false;
    GLuint m_framebuffer = 0;
    GLuint m_colorBuffer = 0;
    GLuint m_depthBuffer = 0;

    bool createBuffers();
    void deleteBuffers();
    void captureFrame();
    void tick(float dt);
    void waitForRestart(float dt);
    void finishAudio();
    void finishVideo();
    void end();
    void muteGame(bool mute);
};
