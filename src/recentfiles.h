// The drawings opened or saved lately, newest first, remembered between runs.
#pragma once
#include <QStringList>
#include <functional>

class QMenu;

namespace recent {

constexpr int Max = 8;

QStringList files();                    // newest first, without files that are no longer there
void add(const QString &path);          // call after a drawing was opened or saved
void clear();

// Keeps `menu` filled with the list plus "Clear this list"; `open` is called with the chosen file.
void attach(QMenu *menu, std::function<void(const QString &)> open);

} // namespace recent
