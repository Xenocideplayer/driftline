// Keeps a backup of unsaved work while you draw, so a crash or a power cut loses next to nothing.
#pragma once
#include "document.h"

#include <QDateTime>
#include <QLockFile>
#include <QThreadPool>
#include <QTimer>
#include <functional>
#include <memory>

class QWidget;

class Autosave : public QObject {
    Q_OBJECT
public:
    // `file` tells where the drawing is saved right now (empty if nowhere yet); it is noted beside the backup.
    // A backup is written `pauseMs` after the last change, and at least every `longestMs` of non-stop work.
    Autosave(Document *doc, std::function<QString()> file, QObject *parent = nullptr, int pauseMs = 5000,
             int longestMs = 60000);
    std::function<bool()> busy;      // true while the drawing holds an unfinished change
    ~Autosave() override;               // closing normally leaves no backup behind

    QString backupFile() const { return m_base + ".drift"; }

    // A backup that a window which is no longer running left behind.
    struct Found {
        QString backup;
        QString original;               // where that drawing was saved, or empty if it never was
        QDateTime when;
        std::shared_ptr<QLockFile> lock;   // keeps other running Driftlines away from it meanwhile
    };
    static QString folder();
    static QVector<Found> leftBehind();                     // newest first
    static bool ask(QWidget *parent, const Found &found);   // true for "Bring it back"
    static void discard(const Found &found);
    bool restore(const Found &found, QString *error);       // loads it as an unsaved drawing

    // For startup: offers what a crash left behind. True if a drawing was brought back; *file is then
    // where it used to be saved (empty if nowhere), which is the natural place to save it again.
    bool offerRecovery(QWidget *parent, QString *file);

signals:
    // Backups have stopped working (with the reason why), or are fine again (empty).
    void troubleChanged(const QString &reason);

private:
    struct Snapshot {
        QVector<Layer> layers;
        QVector<int> holds;
        QSizeF page;
        QColor background;
        int fps = 0;
        QString file;
        QVector<Symbol> symbols;
        QVector<SoundClip> sounds;
    };
    Snapshot snapshot() const;
    bool alreadyWritten(const Snapshot &s) const;
    void drawingChanged();
    void write();
    void removeBackup();
    void setTrouble(const QString &reason);
    void dropRecovered();

    Document *m_doc;
    std::function<QString()> m_file;
    QString m_base;                     // the backup's path without its ending
    QLockFile m_lock;                   // held while this window has a backup
    Snapshot m_written;                 // what the backup holds
    QVector<Found> m_recovered;         // brought back, and kept until the drawing is safe again
    QString m_trouble;                  // why the last backup failed; empty while they work
    int m_generation = 0;               // goes up when backups are dropped, so late results are ignored
    QTimer m_pause, m_longest;
    QThreadPool m_pool;                 // one thread, so backups are written in order and off the screen's thread
};
