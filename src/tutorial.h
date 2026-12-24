// The optional step-by-step beginner tutorial, shown beside the page.
#pragma once
#include "canvas.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;

struct TutorialStep {
    QString lesson;
    QString title;
    QString text;
    QStringList doneWhen;   // any of these actions completes the step; empty = just read
    int tool;               // what to outline: a Tool, PointAtFrames, or -1
};

class Tutorial : public QWidget {
    Q_OBJECT
public:
    static constexpr int PointAtFrames = 100;

    explicit Tutorial(QWidget *parent = nullptr);

    static const QVector<TutorialStep> &steps();
    void start(int step = 0);
    void stop();
    bool isRunning() const { return m_running; }
    int currentStep() const { return m_step; }
    bool stepDone() const { return m_done; }
    void notify(const QString &action);

signals:
    void highlightTool(int tool);
    void closed();

private:
    void show(int step);

    int m_step = 0;
    bool m_running = false;
    bool m_done = false;
    QComboBox *m_lessons;
    QLabel *m_title, *m_text, *m_status, *m_count;
    QProgressBar *m_progress;
    QPushButton *m_back, *m_next;
};
