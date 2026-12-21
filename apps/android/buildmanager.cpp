// SPDX-License-Identifier: GPL-3.0-or-later
#include "buildmanager.h"

#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

using namespace pnui;

BuildManager::BuildManager(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  auto* f = new QFormLayout();

  recomp_ = new QLineEdit(this);
  f->addRow(tr("Recompilation directory:"), recomp_);

  apk_root_ = new QLineEdit(QString::fromUtf8(qgetenv("ANDROID_HOME"))
                                .isEmpty() ? "apps/android" : "apps/android",
                            this);
  f->addRow(tr("Android project template:"), apk_root_);

  v->addLayout(f);

  auto* row = new QHBoxLayout();
  auto* b_apk = new QPushButton(tr("Package APK project"), this);
  auto* b_native = new QPushButton(tr("Package native executable"), this);
  auto* b_gradle = new QPushButton(tr("Run gradle assembleDebug"), this);
  connect(b_apk, &QPushButton::clicked, this, &BuildManager::package_apk);
  connect(b_native, &QPushButton::clicked, this, &BuildManager::package_native);
  connect(b_gradle, &QPushButton::clicked, this, &BuildManager::gradle_build);
  row->addWidget(b_apk);
  row->addWidget(b_native);
  row->addWidget(b_gradle);
  row->addStretch(1);
  v->addLayout(row);

  bar_ = new QProgressBar(this);
  bar_->setRange(0, 0);
  bar_->setVisible(false);
  v->addWidget(bar_);

  log_ = new QPlainTextEdit(this);
  log_->setReadOnly(true);
  v->addWidget(log_, 1);

  v->addWidget(new QLabel(tr(
      "Packaging copies the Android project template, wires the generated "
      "pn_blocks.s + embedded image into the NDK build, and records the "
      "manifest in the APK assets. Gradle builds need the Android SDK/NDK - "
      "see tools/fetch-toolchain.sh (part of the Peanuts bundle)."), this));
}

void BuildManager::set_manifest(const QJsonObject& m) {
  binary_name_ = m.value("input").toObject().value("name").toString();
  if (binary_name_.isEmpty()) binary_name_ = "pn_app";
  binary_name_.remove(QRegExp("[^A-Za-z0-9_-]"));
  binary_name_.chop(4);  // strip ".elf"
}

void BuildManager::package_apk() {
  QString out = recomp_->text() + "/package-apk";
  QProcess::execute("pnrecomp",
                    {"package", recomp_->text(), "--target", "apk",
                     "--apps-root", apk_root_->text(), "--name", binary_name_});
  log_->appendPlainText(tr("APK project written to %1").arg(out));
}

void BuildManager::package_native() {
  QProcess::execute("pnrecomp",
                    {"package", recomp_->text(), "--target", "native"});
  log_->appendPlainText(
      tr("native executable project written to %1/package-native; build with "
         "make (needs the aarch64 toolchain from the Peanuts bundle)")
          .arg(recomp_->text()));
}

void BuildManager::gradle_build() {
  bar_->setVisible(true);
  QString dir = recomp_->text() + "/package-apk";
  QProcess* g = new QProcess(this);
  connect(g, &QProcess::readyReadStandardOutput, [this, g] {
    log_->appendPlainText(QString::fromUtf8(g->readAllStandardOutput()));
  });
  connect(g, &QProcess::readyReadStandardError, [this, g] {
    log_->appendPlainText(QString::fromUtf8(g->readAllStandardError()));
  });
  connect(g, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
          this, [this](int code) {
            bar_->setVisible(false);
            log_->appendPlainText(code == 0 ? tr("APK built (see build/outputs/apk/debug)")
                                            : tr("gradle failed with code %1").arg(code));
          });
  g->setWorkingDirectory(dir);
  g->start("./gradlew", {"assembleDebug"});
}
