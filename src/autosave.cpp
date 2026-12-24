#include "autosave.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace {

// The files that go with a backup share its name: .json notes where the drawing really lives,
// .lock exists while a running window looks after it.
QString beside(const QString &backup, const QString &ending) { return backup.chopped(6) + ending; }

QVector<int> holdsOf(const Document &doc)
{
    QVector<int> holds;
    for (int i = 0; i < doc.frameCount(); ++i)
        holds.append(doc.hold(i));
    return holds;
}

} // namespace

Autosave::Autosave(Document *doc, std::function<QString()> file, QObject *parent, int pauseMs, int longestMs)
    : QObject(parent), m_doc(doc), m_file(std::move(file)),
      m_base(folder() + "/" + QUuid::createUuid().toString(QUuid::WithoutBraces)), m_lock(m_base + ".lock")
{
    m_lock.setStaleLockTime(0);         // the lock lasts as long as the window, however long that is
    m_pool.setMaxThreadCount(1);
    m_pause.setSingleShot(true);
    m_pause.setInterval(pauseMs);
    m_longest.setSingleShot(true);
    m_longest.setInterval(longestMs);
    connect(&m_pause, &QTimer::timeout, this, &Autosave::write);
    connect(&m_longest, &QTimer::timeout, this, &Autosave::write);
    connect(doc, &Document::changed, this, &Autosave::drawingChanged);
    connect(doc, &Document::statusChanged, this, &Autosave::drawingChanged);
}

Autosave::~Autosave()
{
    // The drawing itself may already be gone here, so only the files are touched.
    blockSignals(true);
    removeBackup();
}

QString Autosave::folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/recovery";
}

Autosave::Snapshot Autosave::snapshot() const
{
    return {m_doc->layers(), holdsOf(*m_doc), m_doc->page, m_doc->background, m_doc->fps(), m_file(),
            m_doc->symbols(), m_doc->sounds()};
}

// Shapes are shared until someone changes them, so the same block of layers means nothing was drawn or
// rubbed out. This is what tells real changes from just looking around (other frames, playback).
bool Autosave::alreadyWritten(const Snapshot &s) const
{
    return s.layers.constData() == m_written.layers.constData() && s.holds == m_written.holds
           && s.page == m_written.page && s.background == m_written.background && s.fps == m_written.fps
           && s.file == m_written.file && s.symbols.constData() == m_written.symbols.constData()
           && s.sounds.constData() == m_written.sounds.constData();
}

void Autosave::drawingChanged()
{
    if (!m_doc->isModified()) {
        removeBackup();                 // saved, or a fresh or newly opened drawing: nothing to protect
        return;
    }
    if (alreadyWritten(snapshot()))
        return;
    m_pause.start();
    if (!m_longest.isActive())
        m_longest.start();
}

void Autosave::write()
{
    m_pause.stop();
    m_longest.stop();
    if (busy && busy()) {       // half-way through a drag: wait until it is finished
        m_pause.start();
        return;
    }
    const Snapshot s = snapshot();
    if (!m_doc->isModified() || alreadyWritten(s))
        return;
    QDir().mkpath(folder());
    if (!m_lock.isLocked() && !m_lock.tryLock()) {
        setTrouble("The backup folder can't be written to.");
        return;
    }
    m_written = s;
    m_pool.start([this, generation = m_generation, s, backup = backupFile()] {
        QSaveFile note(beside(backup, ".json"));
        const QJsonObject about{{"file", s.file}, {"time", QDateTime::currentDateTime().toString(Qt::ISODate)}};
        if (note.open(QIODevice::WriteOnly) && note.write(QJsonDocument(about).toJson()) > 0)
            note.commit();
        // A private copy (sharing the shapes, so it costs nothing) lets the slow part run away from the screen.
        Document copy;
        copy.adopt(s.layers, s.holds, s.page, s.background, s.fps, s.symbols, s.sounds);
        QString error;
        // If this fails the last good backup stays, and the next change tries again.
        if (copy.saveCopy(backup, &error))
            error.clear();
        else if (error.isEmpty())
            error = "The backup could not be written.";
        QMetaObject::invokeMethod(this, [this, generation, error] {      // back on the window's thread
            if (generation != m_generation)
                return;
            setTrouble(error);
            if (error.isEmpty()) {
                dropRecovered();
            } else {
                m_written = Snapshot();     // try again later, even if nothing else is drawn
                m_longest.start();
            }
        }, Qt::QueuedConnection);
    });
}

void Autosave::removeBackup()
{
    m_pause.stop();
    m_longest.stop();
    ++m_generation;
    setTrouble(QString());              // nothing is waiting to be backed up any more
    dropRecovered();                    // saved, or given up on purpose
    if (!m_lock.isLocked()) {
        m_written = Snapshot();
        return;
    }
    m_pool.waitForDone();               // a backup still being written would otherwise come back afterwards
    QFile::remove(backupFile());
    QFile::remove(beside(backupFile(), ".json"));
    m_lock.unlock();
    m_written = Snapshot();
}

void Autosave::dropRecovered()
{
    for (const Found &found : std::as_const(m_recovered))
        discard(found);
    m_recovered.clear();
}

void Autosave::setTrouble(const QString &reason)
{
    if (reason == m_trouble)
        return;
    m_trouble = reason;
    emit troubleChanged(reason);
}

// ---------- after a crash ----------

QVector<Autosave::Found> Autosave::leftBehind()
{
    QVector<Found> found;
    const QFileInfoList backups = QDir(folder()).entryInfoList({"*.drift"}, QDir::Files, QDir::Time);
    for (const QFileInfo &info : backups) {
        Found f{info.absoluteFilePath(), QString(), info.lastModified(), nullptr};
        f.lock = std::make_shared<QLockFile>(beside(f.backup, ".lock"));
        f.lock->setStaleLockTime(0);    // only a window that is really gone gives up its backup
        if (!f.lock->tryLock())
            continue;
        QFile note(beside(f.backup, ".json"));
        if (note.open(QIODevice::ReadOnly)) {
            const QJsonObject about = QJsonDocument::fromJson(note.readAll()).object();
            f.original = about["file"].toString();
            const QDateTime when = QDateTime::fromString(about["time"].toString(), Qt::ISODate);
            if (when.isValid())
                f.when = when;
        }
        found.append(f);
    }
    return found;
}

bool Autosave::ask(QWidget *parent, const Found &found)
{
    const QString name = found.original.isEmpty() ? QString("A drawing that was not saved yet")
                                                  : "\"" + QFileInfo(found.original).completeBaseName() + "\"";
    QMessageBox box(parent);
    box.setWindowTitle("Bring back your drawing?");
    box.setIcon(QMessageBox::Question);
    box.setText("Driftline did not close properly last time. Bring back the drawing you were working on?");
    box.setInformativeText(
        QString("%1, as it was on %2.").arg(name, QLocale().toString(found.when, QLocale::ShortFormat)));
    QPushButton *bring = box.addButton("Bring it back", QMessageBox::AcceptRole);
    box.addButton("Throw it away", QMessageBox::DestructiveRole);
    box.setDefaultButton(bring);
    box.setEscapeButton(bring);         // closing the question must never cost the drawing
    box.exec();
    return box.clickedButton() == bring;
}

void Autosave::discard(const Found &found)
{
    QFile::remove(found.backup);
    QFile::remove(beside(found.backup, ".json"));
    found.lock->unlock();
}

bool Autosave::restore(const Found &found, QString *error)
{
    Document saved;
    if (!saved.load(found.backup, error))
        return false;
    m_doc->adopt(saved.layers(), holdsOf(saved), saved.page, saved.background, saved.fps(), saved.symbols(),
                 saved.sounds());
    // The old backup goes only once this window has written its own, or the drawing has been saved. The
    // writing waits a moment, so the caller can first say where the drawing lives.
    m_recovered.append(found);
    QTimer::singleShot(0, this, &Autosave::write);
    return true;
}

bool Autosave::offerRecovery(QWidget *parent, QString *file)
{
    const QVector<Found> all = leftBehind();
    for (const Found &found : all) {
        if (!ask(parent, found)) {
            discard(found);
            continue;
        }
        QString error;
        if (restore(found, &error)) {
            *file = found.original;
            return true;                // any others are offered next time
        }
        QMessageBox::warning(parent, "Couldn't bring it back", "Sorry, that backup is damaged and can't be opened.");
        discard(found);
    }
    return false;
}
