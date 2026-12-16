#include <QApplication>

#include "main_window.hpp"
#include "style.hpp"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setPalette(gui::applicationPalette());
    app.setStyleSheet(gui::stylesheet());

    gui::MainWindow window;
    window.show();
    return app.exec();
}
