#include "recentfiles.h"

#include <QDir>
#include <QFileInfo>
#include <QMenu>
#include <QSettings>

namespace {

const char Key[] = "recent/files";

void fill(QMenu *menu, const std::function<void(const QString &)> &open)
{
    menu->clear();
    const QStringList list = recent::files();
    for (int i = 0; i < list.size(); ++i) {
        const QFileInfo info(list[i]);
        // The folder tells apart drawings with the same name; "&&" shows as a plain "&" in a menu.
        const QString label = QString("%1  (%2)").arg(info.fileName(), QDir::toNativeSeparators(info.absolutePath()));
        QAction *action = menu->addAction(QString("&%1  %2").arg(i + 1).arg(QString(label).replace("&", "&&")));
        QObject::connect(action, &QAction::triggered, menu, [open, path = list[i]] { open(path); });
    }
    if (list.isEmpty())
        menu->addAction("Nothing here yet")->setEnabled(false);
    menu->addSeparator();
    menu->addAction("Clear this list", menu, [] { recent::clear(); })->setEnabled(!list.isEmpty());
}

} // namespace

QStringList recent::files()
{
    QStringList list;
    const QStringList stored = QSettings().value(Key).toStringList();
    for (const QString &path : stored)
        if (QFileInfo(path).isFile())
            list.append(path);
    return list;
}

void recent::add(const QString &path)
{
    const QFileInfo added(path);
    QStringList list{QDir::cleanPath(added.absoluteFilePath())};
    // Comparing as files, not as text, so the same drawing spelled another way is not listed twice.
    const QStringList before = files();
    for (const QString &old : before)
        if (QFileInfo(old) != added && list.size() < Max)
            list.append(old);
    QSettings().setValue(Key, list);
}

void recent::clear()
{
    QSettings().remove(Key);
}

void recent::attach(QMenu *menu, std::function<void(const QString &)> open)
{
    // Filled now so the menu is never empty, and again each time it opens so it is never out of date.
    fill(menu, open);
    QObject::connect(menu, &QMenu::aboutToShow, menu, [menu, open] { fill(menu, open); });
}
