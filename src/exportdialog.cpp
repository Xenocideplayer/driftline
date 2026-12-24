#include "exportdialog.h"

#include "aviwriter.h"
#include "gifwriter.h"
#include "svgwriter.h"
#include "tween.h"
#include "videowriter.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace {

struct KindInfo {
    ExportKind kind;
    const char *label;      // the choice in the dialog
    const char *suffix;
    const char *filter;     // for the file dialog
    const char *busy;       // shown while it is being made
    const char *hint;
};

// In the order the dialog offers them.
const KindInfo Kinds[] = {
    {ExportKind::Gif, "Animated GIF", "gif", "Animated GIF (*.gif)", "Making your animated GIF...",
     "A small moving picture that plays by itself in web pages, chats and emails."},
    {ExportKind::Mp4, "Video (MP4)", "mp4", "Video (*.mp4)", "Making your video...",
     "The video most phones, websites and players like, with your sounds. It always shows the page colour."},
    {ExportKind::WebM, "Video for web pages (WebM)", "webm", "Video (*.webm)", "Making your video...",
     "A small video for web pages, with your sounds. It always shows the page colour."},
    {ExportKind::Video, "Video (AVI)", "avi", "Video (*.avi)", "Making your video...",
     "A large, simple video file for video editors, without sound. It always shows the page colour."},
    {ExportKind::Picture, "A picture of this frame (PNG)", "png", "Picture (*.png)", "Saving your picture...",
     "One picture of the frame you are looking at."},
    {ExportKind::Pictures, "A picture of every frame (PNG)", "png", "Pictures (*.png)", "Saving your pictures...",
     "One picture per frame, numbered in order: name-0001.png, name-0002.png and so on."},
    {ExportKind::Sheet, "Every frame on one picture (PNG sprite sheet)", "png", "Picture (*.png)",
     "Saving your picture...",
     "All the frames side by side on one big picture, in rows. Games and web pages can play these."},
    {ExportKind::Svg, "A vector picture of this frame (SVG)", "svg", "Vector picture (*.svg)",
     "Saving your vector picture...",
     "A picture made of shapes, which stays sharp at any size, so there is no size to choose."},
    {ExportKind::AnimatedSvg, "The whole animation as a vector picture (animated SVG)", "svg",
     "Animated vector picture (*.svg)", "Saving your animation...",
     "Moving shapes that stay sharp at any size. It plays in web browsers, without sound."},
};

const KindInfo &info(ExportKind kind)
{
    for (const KindInfo &k : Kinds)
        if (k.kind == kind)
            return k;
    return Kinds[0];
}

bool available(ExportKind kind)
{
    if (kind == ExportKind::Mp4)
        return canMakeVideo(VideoFormat::Mp4);
    if (kind == ExportKind::WebM)
        return canMakeVideo(VideoFormat::WebM);
    return true;
}

bool isVideo(ExportKind kind)
{
    return kind == ExportKind::Video || kind == ExportKind::Mp4 || kind == ExportKind::WebM;
}

bool isShapes(ExportKind kind)    // vector output has no size in pixels
{
    return kind == ExportKind::Svg || kind == ExportKind::AnimatedSvg;
}

const int Percents[] = {50, 100, 200, 400};
const char *const PercentNames[] = {"Half size", "Same as the page", "Twice as big", "Four times as big"};

bool anyExists(const Document &doc, const QString &path)
{
    for (int f = 0, count = moments(doc).size(); f < count; ++f)
        if (QFileInfo::exists(sequenceName(path, f)))
            return true;
    return false;
}

QString doneMessage(ExportKind kind, const Document &doc, const QString &path)
{
    const QString shown = QDir::toNativeSeparators(path);
    if (kind != ExportKind::Pictures)
        return QString("Saved as:\n%1").arg(shown);
    return QString("Saved %1 pictures in:\n%2\n\nThey are named %3 to %4.")
        .arg(moments(doc).size())
        .arg(QDir::toNativeSeparators(QFileInfo(path).path()), QFileInfo(sequenceName(path, 0)).fileName(),
             QFileInfo(sequenceName(path, moments(doc).size() - 1)).fileName());
}

} // namespace

bool exportAs(ExportKind kind, const Document &doc, int frame, const QString &path, const ExportOptions &options,
              QString *error, const ExportProgress &progress)
{
    switch (kind) {
    case ExportKind::Gif: return exportGif(doc, path, options, error, progress);
    case ExportKind::Video: return exportVideo(doc, path, options, error, progress);
    case ExportKind::Picture: return exportPicture(doc, frame, path, options, error);
    case ExportKind::Pictures: return exportPictures(doc, path, options, error, progress);
    case ExportKind::Sheet: return exportSheet(doc, path, options, error, progress);
    case ExportKind::Svg: return exportSvg(doc, frame, path, options, error);
    case ExportKind::Mp4: return exportMovie(doc, VideoFormat::Mp4, path, options, error, progress);
    case ExportKind::WebM: return exportMovie(doc, VideoFormat::WebM, path, options, error, progress);
    case ExportKind::AnimatedSvg: return exportAnimatedSvg(doc, path, options, error, progress);
    }
    return false;
}

ExportDialog::ExportDialog(const Document *doc, QWidget *parent) : QDialog(parent), m_doc(doc)
{
    setWindowTitle("Export");
    auto *layout = new QVBoxLayout(this);

    auto *what = new QGroupBox("What would you like to make?");
    auto *whatLayout = new QVBoxLayout(what);
    m_kinds = new QButtonGroup(this);
    for (const KindInfo &k : Kinds) {
        auto *choice = new QRadioButton(k.label);
        if (!available(k.kind)) {
            choice->setText(QString("%1 - needs ffmpeg").arg(QString(k.label)));
            choice->setToolTip("ffmpeg is a free program that makes videos. It wasn't found on this computer.");
            choice->setEnabled(false);
        }
        m_kinds->addButton(choice, int(k.kind));
        whatLayout->addWidget(choice);
    }
    layout->addWidget(what);

    auto *how = new QGroupBox("How should it look?");
    auto *howLayout = new QVBoxLayout(how);
    m_size = new QComboBox;
    for (int percent : Percents)
        m_size->addItem(QString(), percent);     // refresh() writes the words, with the size in pixels
    m_size->setToolTip("How big the result is, compared with your page.");
    howLayout->addWidget(new QLabel("Size:"));
    howLayout->addWidget(m_size);
    m_transparent = new QCheckBox("See-through background");
    m_transparent->setToolTip("Leaves the page colour out, so whatever is behind the picture shows through.");
    howLayout->addWidget(m_transparent);
    m_dither = new QCheckBox("Smoother colour blends");
    m_dither->setToolTip("A GIF has only 256 colours. This mixes tiny dots of them to imitate the others "
                         "(called dithering). The file may be bigger.");
    howLayout->addWidget(m_dither);
    layout->addWidget(how);

    m_hint = new QLabel;
    m_hint->setWordWrap(true);
    m_hint->setMinimumWidth(380);
    m_hint->setMinimumHeight(fontMetrics().lineSpacing() * 3);
    m_hint->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(m_hint);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    m_go = buttons->addButton("Choose where to save...", QDialogButtonBox::AcceptRole);
    m_go->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &ExportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &ExportDialog::reject);
    connect(m_kinds, &QButtonGroup::idClicked, this, &ExportDialog::refresh);
    connect(m_size, &QComboBox::currentIndexChanged, this, &ExportDialog::refresh);

    const QSettings settings;
    setKind(ExportKind(qBound(0, settings.value("export/kind", 0).toInt(), int(std::size(Kinds)) - 1)));
    setOptions({settings.value("export/percent", 100).toInt(), settings.value("export/transparent", false).toBool(),
                settings.value("export/dither", true).toBool()});
}

ExportKind ExportDialog::kind() const
{
    return ExportKind(m_kinds->checkedId());
}

void ExportDialog::setKind(ExportKind kind)
{
    // A remembered kind that this computer can no longer make falls back to the first one.
    m_kinds->button(int(available(kind) ? kind : ExportKind::Gif))->setChecked(true);
    refresh();
}

ExportOptions ExportDialog::options() const
{
    return {m_size->currentData().toInt(), m_transparent->isEnabled() && m_transparent->isChecked(),
            kind() == ExportKind::Gif && m_dither->isChecked()};
}

void ExportDialog::setOptions(const ExportOptions &options)
{
    m_size->setCurrentIndex(std::max(0, m_size->findData(options.percent)));
    m_transparent->setChecked(options.transparent);
    m_dither->setChecked(options.dither);
    refresh();
}

QSize ExportDialog::pixels(int percent) const
{
    if (kind() == ExportKind::Sheet)
        return sheetSize(*m_doc, percent);
    return isVideo(kind()) ? videoSize(*m_doc, percent) : exportSize(*m_doc, percent);
}

QString ExportDialog::problem() const
{
    if (isShapes(kind()))
        return QString();
    const QSize size = pixels(options().percent);
    if (kind() == ExportKind::Mp4)
        return movieSizeProblem(VideoFormat::Mp4, size);
    return sizeProblem(size);
}

// Shows what the current choices mean: the pixel sizes, which options apply, and anything in the way.
void ExportDialog::refresh()
{
    if (m_kinds->checkedId() < 0)
        return;
    for (int i = 0; i < m_size->count(); ++i) {
        const QSize size = pixels(Percents[i]);
        m_size->setItemText(i, QString("%1: %2 \u00D7 %3 pixels").arg(QString(PercentNames[i])).arg(size.width())
                                   .arg(size.height()));
    }
    m_size->setEnabled(!isShapes(kind()));
    m_transparent->setEnabled(!isVideo(kind()));
    m_dither->setEnabled(kind() == ExportKind::Gif);
    const QString trouble = problem();
    m_hint->setText(trouble.isEmpty() ? QString(info(kind()).hint) : trouble);
    m_go->setEnabled(trouble.isEmpty());
}

void ExportDialog::accept()
{
    if (!problem().isEmpty())
        return;
    QSettings settings;
    settings.setValue("export/kind", int(kind()));
    settings.setValue("export/percent", m_size->currentData().toInt());
    settings.setValue("export/transparent", m_transparent->isChecked());
    settings.setValue("export/dither", m_dither->isChecked());
    QDialog::accept();
}

bool showExportDialog(QWidget *parent, Document *doc, int currentFrame)
{
    ExportDialog dialog(doc, parent);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    const ExportKind kind = dialog.kind();
    const KindInfo &k = info(kind);

    QSettings settings;
    const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString folder = settings.value("export/folder", pictures).toString();
    // The numbered pictures get their own "replace?" question below, about the files really written.
    QString path = QFileDialog::getSaveFileName(
        parent, "Export", QString("%1/drawing.%2").arg(folder, QString(k.suffix)), k.filter, nullptr,
        kind == ExportKind::Pictures ? QFileDialog::DontConfirmOverwrite : QFileDialog::Options());
    if (path.isEmpty())
        return false;
    if (QFileInfo(path).suffix().compare(k.suffix, Qt::CaseInsensitive) != 0) {
        path += QString(".") + k.suffix;
        // The dialog asked about the name as typed, not about this one.
        if (kind != ExportKind::Pictures && QFileInfo::exists(path)
            && QMessageBox::question(parent, "Replace the file?",
                                     QFileInfo(path).fileName() + " is already there. Replace it?")
                   != QMessageBox::Yes)
            return false;
    }
    settings.setValue("export/folder", QFileInfo(path).path());
    if (kind == ExportKind::Pictures && anyExists(*doc, path)
        && QMessageBox::question(parent, "Replace pictures?",
                                 QString("Some pictures named %1 and so on are already in that folder. Replace them?")
                                     .arg(QFileInfo(sequenceName(path, 0)).fileName()))
               != QMessageBox::Yes)
        return false;

    QProgressDialog busy(k.busy, "Cancel", 0, 1, parent);
    busy.setWindowTitle("Export");
    busy.setWindowModality(Qt::WindowModal);
    busy.setMinimumDuration(300);
    QString error;
    const bool ok = exportAs(kind, *doc, currentFrame, path, dialog.options(), &error, [&busy](int done, int total) {
        busy.setMaximum(total);
        busy.setValue(done);     // also keeps the window responsive, so Cancel can be clicked
        return !busy.wasCanceled();
    });
    busy.reset();
    if (ok)
        QMessageBox::information(parent, "Export finished", doneMessage(kind, *doc, path));
    else if (!error.isEmpty())
        QMessageBox::warning(parent, "Couldn't export", error);
    return ok;
}
