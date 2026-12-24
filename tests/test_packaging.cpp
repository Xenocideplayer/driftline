// Packaging: the app icon at every size, the .ico writer, and the files kept under packaging/.
#include "appicon.h"
#include "harness.h"
#include "icons.h"

#include <QTemporaryDir>

class PackagingTests : public QObject {
    Q_OBJECT

    static QString kept(const QString &name) { return QString(DRIFTLINE_SOURCE_DIR "/packaging/") + name; }

    static QByteArray fileBytes(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    // How far apart two pictures are: the average difference per colour channel, 0 (same) to 255.
    static double difference(const QImage &first, const QImage &second)
    {
        if (first.size() != second.size() || first.isNull())
            return 255;
        const QImage a = first.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QImage b = second.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        double sum = 0;
        for (int y = 0; y < a.height(); ++y) {
            for (int x = 0; x < a.width(); ++x) {
                const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                sum += qAbs(qRed(p) - qRed(q)) + qAbs(qGreen(p) - qGreen(q)) + qAbs(qBlue(p) - qBlue(q))
                       + qAbs(qAlpha(p) - qAlpha(q));
            }
        }
        return sum / (4.0 * a.width() * a.height());
    }

    // Reads an .ico file strictly, the way Windows lays it out; an empty list means it is not a valid one.
    static QVector<QImage> readIco(const QByteArray &bytes)
    {
        QDataStream in(bytes);
        in.setByteOrder(QDataStream::LittleEndian);
        quint16 reserved, type, count;
        in >> reserved >> type >> count;
        if (reserved != 0 || type != 1)
            return {};
        QVector<QImage> pictures;
        for (int i = 0; i < count; ++i) {
            quint8 w, h, colours, zero;
            quint16 planes, bits;
            quint32 length, offset;
            in >> w >> h >> colours >> zero >> planes >> bits >> length >> offset;
            const int size = w ? w : 256;
            const QByteArray data = bytes.mid(offset, length);
            if (in.status() != QDataStream::Ok || w != h || bits != 32 || quint32(data.size()) != length)
                return {};
            const QImage picture = data.startsWith("\x89PNG") ? QImage::fromData(data, "PNG") : readIcoBitmap(data, size);
            if (picture.width() != size || picture.height() != size)
                return {};
            pictures.append(picture);
        }
        return pictures;
    }

    static QImage readIcoBitmap(const QByteArray &data, int size)
    {
        QDataStream in(data);
        in.setByteOrder(QDataStream::LittleEndian);
        quint32 headerSize, compression;
        qint32 width, height;
        quint16 planes, bits;
        in >> headerSize >> width >> height >> planes >> bits >> compression;
        const int maskBytes = (size + 31) / 32 * 4 * size;
        if (headerSize != 40 || width != size || height != size * 2 || planes != 1 || bits != 32 || compression != 0
            || data.size() != 40 + size * size * 4 + maskBytes)
            return {};
        in.skipRawData(20);
        QImage picture(size, size, QImage::Format_ARGB32);
        for (int y = size - 1; y >= 0; --y) {
            for (int x = 0; x < size; ++x) {
                quint32 argb;
                in >> argb;
                picture.setPixel(x, y, argb);
            }
        }
        return picture;
    }

private slots:
    void iconMatchesTheWindowIcon()
    {
        const QImage inWindow = appIcon().pixmap(64, 64).toImage();
        QVERIFY2(difference(appIconImage(64), inWindow) < 0.5,
                 "appIconImage() in appicon.cpp and appIcon() in icons.cpp no longer draw the same picture");
    }

    void iconIsDrawnFreshAtEverySize()
    {
        for (int size : appIconSizes()) {
            const QImage icon = appIconImage(size);
            QCOMPARE(icon.size(), QSize(size, size));
            QCOMPARE(qAlpha(icon.pixel(0, 0)), 0);                                  // rounded corners are see-through
            QCOMPARE(icon.pixelColor(size / 2, size / 8), QColor(38, 50, 66));      // the dark tile
            const QColor wave = icon.pixelColor(size / 2, size / 2);                // the wave crosses the middle
            QVERIFY2(wave.green() > 200 && wave.red() < 110, qPrintable(QString::number(size)));
        }
        // A blown-up small picture would be soft; a freshly drawn one has a crisp edge.
        const QImage big = appIconImage(256);
        const QImage stretched = appIconImage(64).scaled(256, 256, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QVERIFY(difference(big, stretched) > 0.5);
    }

    void icoFileHoldsEverySize()
    {
        const QVector<QImage> pictures = readIco(appIconIco());
        const QVector<int> sizes = appIconSizes();
        QCOMPARE(pictures.size(), sizes.size());
        for (int i = 0; i < sizes.size(); ++i)
            QCOMPARE(pictures[i].convertToFormat(QImage::Format_ARGB32),
                     appIconImage(sizes[i]).convertToFormat(QImage::Format_ARGB32));
    }

    void writeIconsSavesEveryFile()
    {
        QTemporaryDir dir;
        QString error;
        QVERIFY2(writeAppIcons(dir.filePath("icons"), &error), qPrintable(error));
        QCOMPARE(fileBytes(dir.filePath("icons/driftline.ico")), appIconIco());
        for (int size : appIconSizes()) {
            const QImage saved(dir.filePath(QString("icons/driftline-%1.png").arg(size)));
            QCOMPARE(difference(saved, appIconImage(size)), 0.0);
        }
    }

    void writeIconsSaysWhatWentWrong()
    {
        QTemporaryDir dir;
        QFile blocker(dir.filePath("taken"));
        QVERIFY(blocker.open(QIODevice::WriteOnly));    // a file where the folder should go
        blocker.close();
        QString error;
        QVERIFY(!writeAppIcons(dir.filePath("taken"), &error));
        QVERIFY(!error.isEmpty());
    }

    // The files the installers ship are made by "driftline --write-icons packaging/icons".
    // Qt versions smooth edges a touch differently, so "the same" allows a hair of difference.
    void keptIconFilesAreUpToDate()
    {
        const char *hint = "run: driftline --write-icons packaging/icons";
        const QVector<QImage> inIco = readIco(fileBytes(kept("icons/driftline.ico")));
        const QVector<int> sizes = appIconSizes();
        QVERIFY2(inIco.size() == sizes.size(), hint);
        for (int i = 0; i < sizes.size(); ++i) {
            QVERIFY2(difference(inIco[i], appIconImage(sizes[i])) < 1.0, hint);
            const QImage png(kept(QString("icons/driftline-%1.png").arg(sizes[i])));
            QVERIFY2(difference(png, appIconImage(sizes[i])) < 1.0, hint);
        }
    }

    void linuxMenuEntryAndFileTypeAgree()
    {
        const QStringList entry = QString::fromUtf8(fileBytes(kept("linux/driftline.desktop"))).split('\n');
        const QString fileType = QString::fromUtf8(fileBytes(kept("linux/driftline.xml")));
        QVERIFY(entry.contains("Exec=driftline %f"));
        QVERIFY(entry.contains("Icon=driftline"));
        QVERIFY(fileType.contains("<mime-type type=\"application/x-driftline\">"));
        QVERIFY(fileType.contains("<glob pattern=\"*.drift\"/>"));
        const QStringList mime = entry.filter(QRegularExpression("^MimeType=(.*;)?application/x-driftline;"));
        QCOMPARE(mime.size(), 1);
    }

    void flatpakManifestMatchesWhatIsInstalled()
    {
        QJsonParseError problem;
        const QJsonDocument json = QJsonDocument::fromJson(fileBytes(kept("linux/org.driftline.Driftline.json")), &problem);
        QVERIFY2(problem.error == QJsonParseError::NoError, qPrintable(problem.errorString()));
        const QJsonObject manifest = json.object();
        QCOMPARE(manifest["id"].toString(), QString("org.driftline.Driftline"));
        QCOMPARE(manifest["command"].toString(), QString("driftline"));
        // Flatpak only shows a menu entry, icon and file type that carry the app's id, so these three
        // must name the files and the icon that "cmake --install" puts in place.
        QVERIFY(QFile::exists(kept("linux/" + manifest["rename-desktop-file"].toString())));
        QVERIFY(QFile::exists(kept("linux/" + manifest["rename-mime-file"].toString())));
        QVERIFY(fileBytes(kept("linux/driftline.desktop")).contains(
            "Icon=" + manifest["rename-icon"].toString().toUtf8()));
        const QJsonObject source = manifest["modules"].toArray()[0].toObject()["sources"].toArray()[0].toObject();
        const QString from = QDir(kept("linux")).absoluteFilePath(source["path"].toString());
        QVERIFY(QFile::exists(from + "/CMakeLists.txt"));
    }

    void linuxScriptsKeepUnixLineEndings()
    {
        // A Windows line ending makes "sh" fail in confusing ways.
        for (const char *name : {"linux/appimage.sh", "../build.sh"}) {
            const QByteArray script = fileBytes(kept(name));
            QVERIFY2(script.startsWith("#!/bin/sh\n"), name);
            QVERIFY2(!script.contains('\r'), name);
        }
    }
};

DRIFT_TEST(PackagingTests)
#include "test_packaging.moc"
