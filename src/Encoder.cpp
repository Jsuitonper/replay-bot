#include "Encoder.hpp"

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <csignal>
    #include <fcntl.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

#include <cstdio>

// ---------------------------------------------------------------- Process

Process::~Process() {
    kill();
}

#ifdef _WIN32

static std::wstring widen(std::string const& text) {
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

static std::string narrow(std::wstring const& wide) {
    if (wide.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string text(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), size, nullptr, nullptr);
    return text;
}

static bool isFile(std::string const& path) {
    auto attributes = GetFileAttributesW(widen(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// Règles de guillemets de la ligne de commande Windows
static std::string quote(std::string const& arg) {
    if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) return arg;
    std::string out = "\"";
    size_t slashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            slashes++;
            continue;
        }
        out.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, '\\');
    return out + "\"";
}

bool Process::start(std::vector<std::string> const& args, std::string const& logPath, bool withInput) {
    std::string command;
    for (auto const& arg : args) command += (command.empty() ? "" : " ") + quote(arg);
    auto wideCommand = widen(command);

    SECURITY_ATTRIBUTES inherit {};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = TRUE;

    HANDLE log = CreateFileW(
        widen(logPath).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &inherit, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (log == INVALID_HANDLE_VALUE) return false;

    HANDLE childInput = nullptr, ourInput = nullptr;
    if (withInput) {
        if (!CreatePipe(&childInput, &ourInput, &inherit, 16 * 1024 * 1024)) {
            CloseHandle(log);
            return false;
        }
        SetHandleInformation(ourInput, HANDLE_FLAG_INHERIT, 0);
    }
    else {
        childInput = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    }

    STARTUPINFOW startup {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = childInput;
    startup.hStdOutput = log;
    startup.hStdError = log;
    PROCESS_INFORMATION info {};
    BOOL ok = CreateProcessW(
        nullptr, wideCommand.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &startup, &info
    );
    CloseHandle(log);
    if (childInput && childInput != INVALID_HANDLE_VALUE) CloseHandle(childInput);
    if (!ok) {
        if (ourInput) CloseHandle(ourInput);
        return false;
    }
    CloseHandle(info.hThread);
    m_process = info.hProcess;
    m_input = ourInput;
    return true;
}

bool Process::write(void const* data, size_t size) {
    auto bytes = static_cast<char const*>(data);
    while (size > 0) {
        DWORD written = 0;
        DWORD chunk = size > 8 * 1024 * 1024 ? 8 * 1024 * 1024 : static_cast<DWORD>(size);
        if (!m_input || !WriteFile(m_input, bytes, chunk, &written, nullptr) || written == 0) return false;
        bytes += written;
        size -= written;
    }
    return true;
}

void Process::closeInput() {
    if (m_input) CloseHandle(m_input);
    m_input = nullptr;
}

int Process::wait() {
    closeInput();
    if (!m_process) return -1;
    DWORD code = 1;
    WaitForSingleObject(m_process, INFINITE);
    GetExitCodeProcess(m_process, &code);
    CloseHandle(m_process);
    m_process = nullptr;
    return static_cast<int>(code);
}

void Process::kill() {
    if (m_process) TerminateProcess(m_process, 1);
    wait();
}

#else

static bool isFile(std::string const& path) {
    return access(path.c_str(), X_OK) == 0;
}

bool Process::start(std::vector<std::string> const& args, std::string const& logPath, bool withInput) {
    int pipes[2] = { -1, -1 };
    if (withInput) {
        signal(SIGPIPE, SIG_IGN);
        if (pipe(pipes) != 0) return false;
        fcntl(pipes[1], F_SETFD, FD_CLOEXEC);
    }
    std::vector<char*> argv;
    for (auto const& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);

    int pid = fork();
    if (pid == 0) {
        int log = open(logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        int input = withInput ? pipes[0] : open("/dev/null", O_RDONLY);
        dup2(input, 0);
        dup2(log, 1);
        dup2(log, 2);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    if (withInput) close(pipes[0]);
    if (pid < 0) {
        if (withInput) close(pipes[1]);
        return false;
    }
    m_process = pid;
    m_input = pipes[1];
    return true;
}

bool Process::write(void const* data, size_t size) {
    auto bytes = static_cast<char const*>(data);
    while (size > 0) {
        auto written = ::write(m_input, bytes, size);
        if (written <= 0) return false;
        bytes += written;
        size -= written;
    }
    return true;
}

void Process::closeInput() {
    if (m_input >= 0) close(m_input);
    m_input = -1;
}

int Process::wait() {
    closeInput();
    if (m_process < 0) return -1;
    int status = 0;
    waitpid(m_process, &status, 0);
    m_process = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

void Process::kill() {
    if (m_process >= 0) ::kill(m_process, SIGKILL);
    wait();
}

#endif

// ---------------------------------------------------------------- ffmpeg

static std::vector<std::string> codecArgs(std::string const& codec, int quality, int fps) {
    auto q = std::to_string(quality);
    std::vector<std::string> args { "-c:v", codec };
    auto add = [&args](std::initializer_list<char const*> list) { args.insert(args.end(), list.begin(), list.end()); };

    if (codec.ends_with("_nvenc")) add({ "-preset", "p5", "-tune", "hq", "-rc", "vbr", "-b:v", "0", "-cq", q.c_str() });
    else if (codec.ends_with("_amf")) add({ "-quality", "quality", "-rc", "cqp", "-qp_i", q.c_str(), "-qp_p", q.c_str() });
    else add({ "-preset", "fast", "-crf", q.c_str() });

    if (codec.starts_with("hevc") || codec == "libx265") add({ "-tag:v", "hvc1" });
    args.insert(args.end(), { "-g", std::to_string(fps * 2) });
    return args;
}

std::string ffmpeg::find(std::string const& customPath) {
    if (!customPath.empty() && isFile(customPath)) return customPath;
#ifdef _WIN32
    wchar_t path[MAX_PATH] {};
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, path, nullptr) > 0) return narrow(path);
    // winget : trouvé même si le jeu a été lancé avant la mise à jour du PATH
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH) > 0) {
        auto link = narrow(path) + "\\Microsoft\\WinGet\\Links\\ffmpeg.exe";
        if (isFile(link)) return link;
    }
#else
    for (auto path : { "/usr/local/bin/ffmpeg", "/usr/bin/ffmpeg" }) {
        if (isFile(path)) return path;
    }
#endif
    return {};
}

std::string ffmpeg::pickCodec(
    std::string const& ffmpeg, std::vector<std::string> const& codecs, int width, int height, int fps, std::string const& log
) {
    auto source = "color=c=black:s=" + std::to_string(width) + "x" + std::to_string(height) + ":r=" + std::to_string(fps);
    for (auto const& codec : codecs) {
        std::vector<std::string> args {
            ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin",
            "-f", "lavfi", "-i", source, "-frames:v", "3", "-pix_fmt", "yuv420p"
        };
        auto extra = codecArgs(codec, 20, fps);
        args.insert(args.end(), extra.begin(), extra.end());
        args.insert(args.end(), { "-f", "null", "-" });
        Process process;
        if (process.start(args, log, false) && process.wait() == 0) return codec;
    }
    return {};
}

bool ffmpeg::mux(
    std::string const& ffmpeg, std::string const& video, std::string const& audio, double seconds, std::string const& output, std::string const& log
) {
    Process process;
    return process.start({
        ffmpeg, "-hide_banner", "-loglevel", "warning", "-nostdin", "-y",
        "-i", video, "-i", audio, "-map", "0:v:0", "-map", "1:a:0",
        "-c:v", "copy", "-c:a", "aac", "-b:a", "320k", "-af", "apad",
        "-t", std::to_string(seconds), "-movflags", "+faststart", output
    }, log, false) && process.wait() == 0;
}

// ---------------------------------------------------------------- VideoEncoder

VideoEncoder::~VideoEncoder() {
    abort();
}

bool VideoEncoder::start(VideoConfig const& config) {
    abort();
    std::vector<std::string> args {
        config.ffmpeg, "-hide_banner", "-loglevel", "warning", "-y",
        "-f", "rawvideo", "-pixel_format", "bgra",
        "-video_size", std::to_string(config.width) + "x" + std::to_string(config.height),
        "-framerate", std::to_string(config.fps), "-i", "pipe:0", "-an",
        // OpenGL donne l'image à l'envers ; bt709 pour garder les bonnes couleurs
        "-vf", "vflip,scale=in_range=pc:out_range=tv:out_color_matrix=bt709:flags=bicubic+accurate_rnd+full_chroma_int,format=yuv420p",
        "-color_range", "tv", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709"
    };
    auto extra = codecArgs(config.codec, config.quality, config.fps);
    args.insert(args.end(), extra.begin(), extra.end());
    args.push_back(config.output);
    if (!m_process.start(args, config.log, true)) return false;

    m_frameSize = static_cast<size_t>(config.width) * config.height * 4;
    m_pending.clear();
    m_free.clear();
    m_allocated = 0;
    m_closing = false;
    m_failed = false;
    m_running = true;
    m_thread = std::thread([this] { this->run(); });
    return true;
}

std::vector<uint8_t> VideoEncoder::takeBuffer() {
    std::unique_lock lock(m_mutex);
    if (m_free.empty() && m_allocated < MAX_BUFFERS) {
        m_allocated++;
        lock.unlock();
        return std::vector<uint8_t>(m_frameSize);
    }
    m_changed.wait(lock, [this] { return !m_free.empty() || m_failed; });
    if (m_free.empty()) return std::vector<uint8_t>(m_frameSize);
    auto buffer = std::move(m_free.back());
    m_free.pop_back();
    return buffer;
}

bool VideoEncoder::push(std::vector<uint8_t>&& frame) {
    std::lock_guard lock(m_mutex);
    if (!m_running || m_failed) return false;
    m_pending.push_back(std::move(frame));
    m_changed.notify_all();
    return true;
}

void VideoEncoder::run() {
    while (true) {
        std::unique_lock lock(m_mutex);
        m_changed.wait(lock, [this] { return !m_pending.empty() || m_closing; });
        if (m_pending.empty()) return;
        auto frame = std::move(m_pending.front());
        m_pending.pop_front();
        lock.unlock();

        bool ok = m_process.write(frame.data(), frame.size());

        lock.lock();
        m_free.push_back(std::move(frame));
        if (!ok) m_failed = true;
        m_changed.notify_all();
        if (!ok) return;
    }
}

bool VideoEncoder::finish() {
    if (!m_running) return false;
    {
        std::lock_guard lock(m_mutex);
        m_closing = true;
        m_changed.notify_all();
    }
    m_thread.join();
    m_running = false;
    m_free.clear();
    m_pending.clear();
    return m_process.wait() == 0 && !m_failed;
}

void VideoEncoder::abort() {
    if (!m_running) return;
    {
        std::lock_guard lock(m_mutex);
        m_closing = true;
        m_pending.clear();
        m_changed.notify_all();
    }
    // Tue ffmpeg d'abord : ça débloque le thread s'il est en train d'écrire.
    m_process.kill();
    m_thread.join();
    m_running = false;
    m_free.clear();
}
