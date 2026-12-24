// Driftline's icon at any size, and the icon files the installers need.
// "driftline --write-icons FOLDER" saves them; the results are kept in packaging/icons.
#pragma once
#include <QImage>
#include <QVector>

QVector<int> appIconSizes();                                  // the sizes that are shipped, small to large
QImage appIconImage(int size);
QByteArray appIconIco();                                      // a Windows .ico file holding every size
bool writeAppIcons(const QString &folder, QString *error);    // driftline.ico and driftline-<size>.png
