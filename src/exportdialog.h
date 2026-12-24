// File > Export: choosing what to make from the drawing (a GIF, a video, pictures or an SVG), then making it.
#pragma once
#include "render.h"

#include <QDialog>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

// New kinds go at the end: the last choice is remembered by its number.
enum class ExportKind { Gif, Video, Picture, Pictures, Sheet, Svg, Mp4, WebM, AnimatedSvg };

// Makes any kind of export without showing anything, so the menu, the dialog and the tests share one way in.
// `frame` is used by the kinds that save a single frame. False with *error empty means it was stopped.
bool exportAs(ExportKind kind, const Document &doc, int frame, const QString &path, const ExportOptions &options,
              QString *error, const ExportProgress &progress = {});

// Asks what to make, how big, and whether the page colour is kept. It remembers the answers for next time.
class ExportDialog : public QDialog {
    Q_OBJECT
public:
    explicit ExportDialog(const Document *doc, QWidget *parent = nullptr);
    ExportKind kind() const;
    void setKind(ExportKind kind);
    ExportOptions options() const;          // only what the chosen kind can use
    void setOptions(const ExportOptions &options);
    QString problem() const;                // why this choice can't be made, or empty when it can
    void accept() override;

private:
    void refresh();
    QSize pixels(int percent) const;

    const Document *m_doc;
    QButtonGroup *m_kinds;
    QComboBox *m_size;
    QCheckBox *m_transparent;
    QCheckBox *m_dither;
    QLabel *m_hint;
    QPushButton *m_go;
};

// The whole conversation: the dialog, where to save, a progress window with Cancel, and a message at the end.
bool showExportDialog(QWidget *parent, Document *doc, int currentFrame);
