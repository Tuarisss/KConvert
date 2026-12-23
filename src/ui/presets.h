#pragma once

#include "../core/backend.h"

namespace kconvert {

struct PinnedPreset {
    QString key;
    QString name;
    QString formatId;
    Options options;
};

// Only normal, independent image/media conversions can become quick actions.
bool canPinPresetFormat(const QString &formatId);
bool loadPinnedPreset(const QString &key, PinnedPreset &preset, QString &error);

// Update only this application's managed per-user service files. This does
// not change preset settings, originals, destination directories or other
// service menus. Removal is used during uninstall; reinstall can recreate pins.
bool refreshPinnedPresetMenus(QString &error);
bool removePinnedPresetMenus(QString &error);

} // namespace kconvert
