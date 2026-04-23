#include "shared_file_storage/client/main_window.hpp"

#include <QApplication>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);

    shared_file_storage::client::MainWindow window;
    window.show();

    return QApplication::exec();
}
