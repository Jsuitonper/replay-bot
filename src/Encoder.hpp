#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Ce fichier ne dépend pas de Geode : il peut être testé hors du jeu.

// Programme externe lancé sans fenêtre, avec accès à son entrée standard.
class Process {
public:
    Process() = default;
    ~Process();
    Process(Process const&) = delete;
    Process& operator=(Process const&) = delete;

    // logPath reçoit tout ce que le programme affiche.
    bool start(std::vector<std::string> const& args, std::string const& logPath, bool withInput);
    bool write(void const* data, size_t size);
    void closeInput();
    int wait();  // code de sortie, -1 si le programme n'a pas pu être lancé
    void kill();

private:
#ifdef _WIN32
    void* m_process = nullptr;
    void* m_input = nullptr;
#else
    int m_process = -1;
    int m_input = -1;
#endif
};

struct VideoConfig {
    std::string ffmpeg;
    std::string codec;
    std::string output;
    std::string log;
    int width = 0;
    int height = 0;
    int fps = 0;
    int quality = 18;
};

namespace ffmpeg {
    // Chemin de ffmpeg, ou une chaîne vide s'il est introuvable.
    std::string find(std::string const& customPath);
    // Premier codec de la liste qui accepte vraiment cette taille et ce framerate.
    std::string pickCodec(std::string const& ffmpeg, std::vector<std::string> const& codecs, int width, int height, int fps, std::string const& log);
    // Assemble la vidéo et le son dans le MP4 final, sans réencoder l'image.
    bool mux(std::string const& ffmpeg, std::string const& video, std::string const& audio, double seconds, std::string const& output, std::string const& log);
}

// Envoie des images BGRA à ffmpeg depuis un thread séparé.
class VideoEncoder {
public:
    ~VideoEncoder();

    bool start(VideoConfig const& config);
    // Buffer à remplir (recyclé). Attend si l'encodeur a trop de retard.
    std::vector<uint8_t> takeBuffer();
    bool push(std::vector<uint8_t>&& frame);
    bool finish();
    void abort();

private:
    static constexpr size_t MAX_BUFFERS = 6;

    Process m_process;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::deque<std::vector<uint8_t>> m_pending;
    std::vector<std::vector<uint8_t>> m_free;
    size_t m_allocated = 0;
    size_t m_frameSize = 0;
    bool m_running = false;
    bool m_closing = false;
    bool m_failed = false;

    void run();
};
