#include "ToastyImport.hpp"
#include <random>

using namespace geode::prelude;

namespace {
    enum Flags : uint32_t {
        FlagPlatformer = 1u << 2,
        FlagTwoPlayer = 1u << 3,
        FlagRngLocked = 1u << 4,
        FlagHasAnchors = 1u << 5,
        FlagCompressed = 1u << 10,
    };
    constexpr size_t PLAYER_STATE_SIZE = 158;

    struct Reader {
        uint8_t const* data;
        size_t size;
        size_t pos = 0;
        bool failed = false;

        template <class T>
        T read() {
            T value {};
            if (failed || size - pos < sizeof(T) || pos > size) {
                failed = true;
                return value;
            }
            std::memcpy(&value, data + pos, sizeof(T));
            pos += sizeof(T);
            return value;
        }
        std::string readString() {
            auto length = read<uint16_t>();
            if (failed || size - pos < length) {
                failed = true;
                return {};
            }
            std::string text(reinterpret_cast<char const*>(data + pos), length);
            pos += length;
            return text;
        }
        void skip(size_t bytes) {
            if (size - pos < bytes) failed = true;
            else pos += bytes;
        }
    };

    struct Header {
        uint32_t flags = 0;
        int32_t levelID = 0;
        std::string levelName;
        double tps = 240.0;
        uint32_t seed = 0;
        size_t tableStart = 0;
    };

    Result<Header> readHeader(std::vector<uint8_t> const& bytes) {
        if (bytes.size() < 16 || std::memcmp(bytes.data(), "TTR3", 4) != 0) return Err("Not a TTR3 file");
        Reader r { bytes.data(), bytes.size(), 4 };
        Header header;
        auto version = r.read<uint16_t>();
        r.read<uint16_t>();
        header.flags = r.read<uint32_t>();
        auto headerLength = r.read<uint32_t>();
        if (r.failed || version != 1 || headerLength > bytes.size()) return Err("Unsupported TTR3 header");
        r.read<uint64_t>();  // format source
        r.read<uint64_t>();  // game version
        header.levelID = r.read<int32_t>();
        header.levelName = r.readString();
        r.readString();  // auteur
        header.tps = r.read<double>();
        r.read<float>();
        r.read<float>();
        r.read<int64_t>();
        header.seed = r.read<uint32_t>();
        if (r.failed) return Err("Truncated TTR3 header");
        header.tableStart = headerLength;
        return Ok(header);
    }

    std::string trim(std::string text) {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
        return text;
    }

    MacroAnchor readAnchorState(Reader& r, uint32_t frame) {
        auto start = r.pos;
        MacroAnchor anchor { .frame = frame };
        anchor.x = r.read<float>();
        anchor.y = r.read<float>();
        anchor.yVelocity = r.read<double>();
        r.read<double>();  // vitesse avant une pente
        anchor.xVelocity = r.read<double>();
        anchor.rotation = r.read<float>();
        r.pos = start;
        r.skip(PLAYER_STATE_SIZE);
        return anchor;
    }
}

asp::fs::Path toasty_import::folder() {
    return dirs::getModsSaveDir() / "toastexgd.toastyreplay" / "replays";
}

std::optional<asp::fs::Path> toasty_import::findFor(GJGameLevel* level) {
    auto files = file::readDirectory(folder());
    if (!files) return std::nullopt;
    int id = level->m_levelID.value();
    auto name = trim(level->m_levelName);
    std::optional<asp::fs::Path> byName;

    for (auto const& path : files.unwrap()) {
        // L'extension est donnée sans le point
        if (path.extension() != "ttr3") continue;
        // Seul le début du fichier sert à reconnaître le niveau.
        auto bytes = file::readBinary(path);
        if (!bytes) continue;
        auto header = readHeader(bytes.unwrap());
        if (!header) continue;
        if (id > 0 && header.unwrap().levelID == id) return path;
        if (!byName && trim(header.unwrap().levelName) == name) byName = path;
    }
    return byName;
}

uint32_t toasty_import::lockedSeed(uint32_t seed, int currentProgress) {
    std::mt19937 mixer(static_cast<unsigned>(seed + currentProgress));
    std::uniform_int_distribution<uint64_t> dist(10000, 999999999);
    return static_cast<uint32_t>(dist(mixer));
}

Result<Macro> toasty_import::convert(asp::fs::Path const& path) {
    GEODE_UNWRAP_INTO(auto bytes, file::readBinary(path));
    GEODE_UNWRAP_INTO(auto header, readHeader(bytes));
    if (std::abs(header.tps - 240.0) > 0.001) return Err("Recorded at {} TPS, only 240 is supported", header.tps);

    // Table des sections
    Reader table { bytes.data(), bytes.size(), header.tableStart };
    auto sectionCount = table.read<uint16_t>();
    struct Section { uint8_t kind; uint64_t offset, size; };
    std::vector<Section> sections;
    uint64_t payloadSize = 0;
    for (int i = 0; i < sectionCount && !table.failed; i++) {
        Section section;
        section.kind = table.read<uint8_t>();
        table.skip(3);
        section.offset = table.read<uint64_t>();
        section.size = table.read<uint64_t>();
        payloadSize = std::max(payloadSize, section.offset + section.size);
        sections.push_back(section);
    }
    if (table.failed || payloadSize == 0 || payloadSize > 512ull * 1024 * 1024) return Err("Invalid TTR3 sections");

    std::vector<uint8_t> payload;
    if (header.flags & FlagCompressed) {
        unsigned char* out = nullptr;
        int length = ZipUtils::ccInflateMemoryWithHint(
            bytes.data() + table.pos, static_cast<unsigned>(bytes.size() - table.pos), &out, static_cast<unsigned>(payloadSize)
        );
        if (!out || length <= 0) return Err("Unable to decompress the replay");
        payload.assign(out, out + length);
        free(out);
    }
    else {
        payload.assign(bytes.begin() + table.pos, bytes.end());
    }
    if (payload.size() < payloadSize) return Err("Truncated TTR3 payload");

    Macro macro;
    macro.levelID = header.levelID;
    macro.levelName = header.levelName;
    macro.completed = true;
    macro.toastyRng = (header.flags & FlagRngLocked) != 0;
    macro.toastySeed = header.seed;
    macro.anchorShift = Macro::UNKNOWN_SHIFT;
    bool twoPlayer = (header.flags & FlagTwoPlayer) != 0;

    auto toFrame = [](double seconds) {
        return static_cast<uint32_t>(std::llround(seconds * 240.0)) * 2;
    };

    for (auto const& section : sections) {
        Reader r { payload.data() + section.offset, static_cast<size_t>(section.size) };
        auto count = r.read<uint64_t>();
        if (section.kind == 1) {
            for (uint64_t i = 0; i < count && !r.failed; i++) {
                auto seconds = r.read<double>();
                auto button = r.read<uint8_t>();
                auto flags = r.read<uint8_t>();
                r.read<uint16_t>();
                if (button < 1 || button > 3) return Err("Invalid button in replay");
                macro.inputs.push_back({
                    toFrame(seconds), button,
                    !(twoPlayer && (flags & 1)),  // en solo, la touche du joueur 2 commande aussi le joueur 1
                    (flags & 2) != 0
                });
            }
        }
        else if (section.kind == 3) {
            for (uint64_t i = 0; i < count && !r.failed; i++) {
                auto frame = toFrame(r.read<double>());
                auto flags = r.read<uint8_t>();
                r.skip(3);
                macro.anchors1.push_back(readAnchorState(r, frame));
                if (flags & 1) macro.anchors2.push_back(readAnchorState(r, frame));
                if (flags & 2) r.skip(8);
                r.skip(8);
            }
        }
        if (r.failed) return Err("Corrupted section {} in replay", section.kind);
    }
    if (macro.inputs.empty()) return Err("The replay has no inputs");

    // Plusieurs inputs peuvent tomber sur le même tick : l'ordre d'origine est gardé.
    std::stable_sort(macro.inputs.begin(), macro.inputs.end(), [](auto const& a, auto const& b) { return a.frame < b.frame; });
    log::info(
        "Imported {}: {} inputs, {} anchors, locked rng {}", path.string(),
        macro.inputs.size(), macro.anchors1.size(), macro.toastyRng
    );
    return Ok(std::move(macro));
}
