#include "Macro.hpp"
#include <Geode/utils/base64.hpp>

using namespace geode::prelude;

constexpr int FORMAT_VERSION = 2;

static std::string packAnchors(std::vector<MacroAnchor> const& anchors) {
    return base64::encode(std::span(
        reinterpret_cast<uint8_t const*>(anchors.data()), anchors.size() * sizeof(MacroAnchor)
    ));
}

static Result<std::vector<MacroAnchor>> unpackAnchors(std::string const& text) {
    GEODE_UNWRAP_INTO(auto bytes, base64::decode(text));
    if (bytes.size() % sizeof(MacroAnchor) != 0) return Err("Truncated anchors in macro");
    std::vector<MacroAnchor> anchors(bytes.size() / sizeof(MacroAnchor));
    if (!bytes.empty()) std::memcpy(anchors.data(), bytes.data(), bytes.size());
    return Ok(std::move(anchors));
}

bool Macro::matches(GJGameLevel* level) const {
    return level && levelID == level->m_levelID.value() && levelName == std::string(level->m_levelName);
}

void Macro::truncate(uint32_t frame) {
    // Tout est trié par frame : il suffit de couper la fin.
    auto cut = [frame](auto& list) {
        while (!list.empty() && list.back().frame >= frame) list.pop_back();
    };
    cut(inputs);
    cut(anchors1);
    cut(anchors2);
    cut(checks);
}

bool Macro::isHeld(size_t count, int button, bool player1, bool twoPlayer) const {
    for (size_t i = std::min(count, inputs.size()); i-- > 0;) {
        auto const& input = inputs[i];
        if (input.button == button && (!twoPlayer || input.player1 == player1)) return input.down;
    }
    return false;
}

asp::fs::Path Macro::folder() {
    return Mod::get()->getSaveDir() / "macros";
}

asp::fs::Path Macro::pathFor(int levelID, std::string const& levelName) {
    return folder() / fmt::format("{}-{}.json", levelID, safeName(levelName));
}

std::string Macro::safeName(std::string const& name) {
    std::string safe;
    for (unsigned char c : name) safe += std::isalnum(c) ? static_cast<char>(c) : '_';
    return safe;
}

Result<> Macro::save() const {
    auto inputList = matjson::Value::array();
    for (auto const& i : inputs) {
        auto entry = matjson::Value::array();
        entry.push(i.frame);
        entry.push(static_cast<int>(i.button));
        entry.push(i.player1);
        entry.push(i.down);
        inputList.push(std::move(entry));
    }

    auto json = matjson::Value::object();
    json["format"] = FORMAT_VERSION;
    json["level-id"] = levelID;
    json["level-name"] = levelName;
    json["seed"] = std::to_string(seed);  // en texte : un uint64 ne tient pas dans un nombre JSON
    json["completed"] = completed;
    json["source"] = source;
    if (toastyRng) json["toasty-seed"] = toastySeed;
    if (anchorShift != 0) json["anchor-shift"] = anchorShift;
    json["inputs"] = std::move(inputList);
    json["anchors1"] = packAnchors(anchors1);
    json["anchors2"] = packAnchors(anchors2);

    GEODE_UNWRAP(file::createDirectoryAll(folder()));
    auto path = pathFor(levelID, levelName);

    // Garde la version précédente, au cas où la nouvelle run serait moins bonne.
    if (auto previous = file::readString(path)) {
        GEODE_UNWRAP(file::writeString(path.string() + ".bak", previous.unwrap()));
    }
    GEODE_UNWRAP(file::writeStringSafe(path, json.dump(matjson::NO_INDENTATION)));
    return Ok();
}

Result<Macro> Macro::load(GJGameLevel* level) {
    auto path = pathFor(level->m_levelID.value(), level->m_levelName);
    GEODE_UNWRAP_INTO(auto json, file::readJson(path));

    GEODE_UNWRAP_INTO(int format, json["format"].asInt());
    if (format < 1 || format > FORMAT_VERSION) return Err("Unsupported macro format {}", format);

    Macro macro;
    GEODE_UNWRAP_INTO(macro.levelID, json["level-id"].asInt());
    GEODE_UNWRAP_INTO(macro.levelName, json["level-name"].asString());
    GEODE_UNWRAP_INTO(auto seed, json["seed"].asString());
    GEODE_UNWRAP_INTO(macro.seed, numFromString<uint64_t>(seed));
    macro.completed = json["completed"].asBool().unwrapOr(false);
    macro.source = json["source"].asString().unwrapOr("replay-bot");
    if (json.contains("toasty-seed")) {
        macro.toastyRng = true;
        macro.toastySeed = static_cast<uint32_t>(json["toasty-seed"].asUInt().unwrapOr(0));
    }
    macro.anchorShift = static_cast<int>(json["anchor-shift"].asInt().unwrapOr(0));

    GEODE_UNWRAP_INTO(auto inputList, json["inputs"].asArray());
    for (auto const& entry : inputList) {
        GEODE_UNWRAP_INTO(auto frame, entry[0].asUInt());
        GEODE_UNWRAP_INTO(auto button, entry[1].asInt());
        GEODE_UNWRAP_INTO(auto player1, entry[2].asBool());
        GEODE_UNWRAP_INTO(auto down, entry[3].asBool());
        if (button < 1 || button > 3) return Err("Invalid button {} in macro", button);
        macro.inputs.push_back({
            static_cast<uint32_t>(frame), static_cast<uint8_t>(button), player1, down
        });
    }
    if (format >= 2) {
        GEODE_UNWRAP_INTO(auto packed1, json["anchors1"].asString());
        GEODE_UNWRAP_INTO(auto packed2, json["anchors2"].asString());
        GEODE_UNWRAP_INTO(macro.anchors1, unpackAnchors(packed1));
        GEODE_UNWRAP_INTO(macro.anchors2, unpackAnchors(packed2));
        return Ok(std::move(macro));
    }
    GEODE_UNWRAP_INTO(auto checkList, json["checks"].asArray());
    for (auto const& entry : checkList) {
        GEODE_UNWRAP_INTO(auto frame, entry[0].asUInt());
        GEODE_UNWRAP_INTO(auto x, entry[1].asDouble());
        GEODE_UNWRAP_INTO(auto y, entry[2].asDouble());
        macro.checks.push_back({
            static_cast<uint32_t>(frame), static_cast<float>(x), static_cast<float>(y)
        });
    }
    return Ok(std::move(macro));
}
