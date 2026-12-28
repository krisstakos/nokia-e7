// Runs the libstdc++ self-test (core/core.cpp, built with the hosted GCC 14
// libstdc++) and shows the result; also writes it to C:\data\cxxtest.log.
#include <QApplication>
#include <QFile>
#include <QLabel>
#include <QTimer>

extern "C" const char* cxxtest_run(void);

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QLabel label;
    label.setAlignment(Qt::AlignLeft | Qt::AlignTop);
    label.setWordWrap(true);
    label.setStyleSheet("QLabel { background: #10161a; color: #e8eef2; font-size: 15px; padding: 8px; }");
    label.setText("running...");
    label.showFullScreen();
    app.processEvents();

    const QString result = QString::fromUtf8(cxxtest_run());
    label.setText(result);
    QFile f("C:/data/cxxtest.log");
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(result.toUtf8());
        f.close();
    }
    return app.exec();
}
