// Runs the test suites:
//   driftline_tests --list              the names of the suites
//   driftline_tests Core [qtest args]   one suite ("Core" or "CoreTests"), e.g. driftline_tests Core zoomStaysSharp
//   driftline_tests [qtest args]        every suite
#include "harness.h"

#include <algorithm>
#include <cstdio>

int main(int argc, char **argv)
{
    QVector<Suite> all = suites();
    std::sort(all.begin(), all.end(), [](const Suite &a, const Suite &b) { return qstrcmp(a.name, b.name) < 0; });
    if (argc > 1 && qstrcmp(argv[1], "--list") == 0) {
        for (const Suite &s : all)
            std::printf("%s\n", s.name);
        return 0;
    }

    QApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    QStringList args = app.arguments();
    QString only;
    if (args.size() > 1 && !args[1].startsWith('-')) {
        for (const Suite &s : all) {
            const QString name = QString::fromLatin1(s.name);
            if (name.compare(args[1], Qt::CaseInsensitive) == 0 || name.compare(args[1] + "Tests", Qt::CaseInsensitive) == 0)
                only = name;
        }
        if (only.isEmpty()) {
            std::fprintf(stderr, "No test suite called '%s'. Use --list.\n", qPrintable(args[1]));
            return 2;
        }
        args.removeAt(1);
    }
    int failed = 0;
    for (const Suite &s : all) {
        if (!only.isEmpty() && only != QLatin1String(s.name))
            continue;
        std::unique_ptr<QObject> test(s.make());
        failed += QTest::qExec(test.get(), args);
    }
    return failed;
}
