// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QCommandLineParser>

#include "mainwindow.h"

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  QApplication::setApplicationName("pn-hybrid");
  QApplication::setApplicationVersion("1.0.0");
  QCommandLineParser p;
  p.setApplicationDescription(
      "pn-hybrid: hybrid PS2 EE static recompiler + emulator - graphical UI");
  p.addHelpOption();
  p.addOption({{"d", "db"}, "open compatibility database", "file"});
  p.addPositionalArgument("binary", "PS2 binary (ELF/ISO/BIN) to open", "[binary]");
  p.process(app);

  MainWindow w;
  if (p.isSet("db")) w.open_db(p.value("db"));
  const QStringList pos = p.positionalArguments();
  if (!pos.isEmpty()) w.open_project(pos.first());
  w.show();
  return app.exec();
}
