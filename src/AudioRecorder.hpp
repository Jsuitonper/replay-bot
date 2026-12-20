#pragma once
#include <string>

// Copie tout le son du jeu (musique + effets) pendant qu'il est joué.
namespace audio_recorder {
    bool start();
    // Arrête et écrit un WAV. Renvoie false si rien n'a été capturé.
    bool stop(std::string const& wavPath);
    void cancel();
}
