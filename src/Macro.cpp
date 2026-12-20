#include "Macro.hpp"

using namespace geode::prelude;

constexpr int FORMAT_VERSION = 1;

bool Macro::matches(GJGameLevel* level) const {
    return level && levelID == level->m_levelID.value() && levelName == std::string(level->m_levelName);
}

void Macro::truncate(uint32_t frame) {
    std::erase_if(inputs, [frame](auto const& i) { return i.frame >= frame; });
    std::erase_if(checks, [frame](auto const& c) { return c.frame >= frame; });
}

bool Macro::isHeld(size_t count, int button, bool player1) const {
    for (size_t i = std::min(count, inputs.size()); i-- > 0;) {
        if (inputs[i].button == button && inputs[i].player1 == player1) return inputs[i].down;
    }
    return false;
}

asp::fs::Path Macro::folder() {
    return Mod::get()->getSaveDir() / "macros";
}

asp::fs::Path Macro::pathFor(int levelID, std::string const& levelName) {
    std::string safe;
    for (unsigned char c : levelName) safe += std::isalnum(c) ? static_cast<char>(c) : '_';
    return folder() / fmt::format("{}-{}.json", levelID, safe);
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
    auto checkList = matjson::Value::array();
    for (auto const& c : checks) {
        auto entry = matjson::Value::array();
        entry.push(c.frame);
        entry.push(c.x);
        entry.push(c.y);
        checkList.push(std::move(entry));
    }

    auto json = matjson::Value::object();
    json["format"] = FORMAT_VERSION;
    json["level-id"] = levelID;
    json["level-name"] = levelName;
    json["seed"] = std::to_string(seed);  // en texte : un uint64 ne tient pas dans un nombre JSON
    json["completed"] = completed;
    json["inputs"] = std::move(inputList);
    json["checks"] = std::move(checkList);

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
    if (format != FORMAT_VERSION) return Err("Unsupported macro format {}", format);

    Macro macro;
    GEODE_UNWRAP_INTO(macro.levelID, json["level-id"].asInt());
    GEODE_UNWRAP_INTO(macro.levelName, json["level-name"].asString());
    GEODE_UNWRAP_INTO(auto seed, json["seed"].asString());
    GEODE_UNWRAP_INTO(macro.seed, numFromString<uint64_t>(seed));
    macro.completed = json["completed"].asBool().unwrapOr(false);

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
