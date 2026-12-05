#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include "usbcart_image_path.h"

namespace usbcart_cache {
constexpr const char *Magic = "USBCART-GAMES 3";
inline const char *Path(bool sd) {
    return sd ? "sdmc:/config/usbcart/sd_games_cache.txt" : "sdmc:/config/usbcart/games_cache.txt";
}
struct Entry { std::string path; unsigned long long size; };
inline std::string Key(const std::string &path) {
    UsbCartImageName image{};
    if (!usbcartImageName(path.c_str(), &image)) return path;
    std::string name(image.image_name);
    name.resize(name.size() - 4);
    std::string key = path.substr(0, path.find_last_of('/') + 1) + name;
    for (auto &c : key) c = (char)std::tolower((unsigned char)c);
    return key;
}
inline void PreferConverted(std::vector<Entry> &entries) {
    FILE *file = std::fopen("sdmc:/config/usbcart/converted_games.txt", "r");
    if (!file) return;
    char line[CM_PATH_MAX + 2];
    while (std::fgets(line, sizeof(line), file)) {
        line[std::strcspn(line, "\r\n")] = 0;
        const std::string wanted(line), key = Key(wanted);
        bool found = false;
        for (const auto &entry : entries) if (entry.path == wanted) found = true;
        if (!found) continue;
        for (auto it = entries.begin(); it != entries.end();)
            if (it->path != wanted && Key(it->path) == key) it = entries.erase(it); else ++it;
    }
    std::fclose(file);
}
inline bool RecordConverted(const std::string &path) {
    std::vector<std::string> paths;
    const std::string key = Key(path);
    FILE *file = std::fopen("sdmc:/config/usbcart/converted_games.txt", "r");
    if (file) {
        char line[CM_PATH_MAX + 2];
        while (paths.size() < 1000 && std::fgets(line, sizeof(line), file)) {
            line[std::strcspn(line, "\r\n")] = 0;
            if (*line && Key(line) != key) paths.emplace_back(line);
        }
        std::fclose(file);
    }
    if (paths.size() == 1000) paths.erase(paths.begin());
    paths.push_back(path);
    file = std::fopen("sdmc:/config/usbcart/converted_games.txt.tmp", "w");
    if (!file) return false;
    bool ok = true;
    for (const auto &entry : paths) if (std::fprintf(file, "%s\n", entry.c_str()) < 0) ok = false;
    if (std::fclose(file)) ok = false;
    if (!ok) return false;
    std::remove("sdmc:/config/usbcart/converted_games.txt");
    return std::rename("sdmc:/config/usbcart/converted_games.txt.tmp", "sdmc:/config/usbcart/converted_games.txt") == 0;
}
inline bool Load(bool sd, std::vector<Entry> &entries, bool &mounted, bool &unsupported, bool preferred = true) {
    FILE *file = std::fopen(Path(sd), "r");
    if (!file) return false;
    char line[CM_PATH_MAX + 64];
    int has_drive = 0, other = 0;
    bool ok = std::fgets(line, sizeof(line), file) &&
        std::strncmp(line, Magic, std::strlen(Magic)) == 0 &&
        std::sscanf(line + std::strlen(Magic), " mounted=%d unsupported=%d", &has_drive, &other) == 2;
    std::vector<Entry> loaded;
    while (ok && std::fgets(line, sizeof(line), file)) {
        char *tab = std::strchr(line, '\t');
        if (!tab || loaded.size() >= 1000) { ok = false; break; }
        *tab = 0;
        char *end = nullptr;
        const unsigned long long size = std::strtoull(line, &end, 10);
        char *path = tab + 1;
        path[std::strcspn(path, "\r\n")] = 0;
        if (end == line || *end || !*path || std::strlen(path) >= CM_PATH_MAX ||
            (sd ? !usbcartSdGamesPath(path) : std::strncmp(path, "ums", 3) != 0)) { ok = false; break; }
        loaded.push_back(Entry{path, size});
    }
    if (std::ferror(file)) ok = false;
    std::fclose(file);
    if (!ok) return false;
    if (preferred) PreferConverted(loaded);
    entries.swap(loaded);
    mounted = has_drive != 0;
    unsupported = other != 0;
    return true;
}
}
