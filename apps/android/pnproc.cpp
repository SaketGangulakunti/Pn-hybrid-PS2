// SPDX-License-Identifier: GPL-3.0-or-later
#include "pnproc.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>

namespace pnui {

PnProc::PnProc(QObject* parent) : QObject(parent) {
  proc_ = new QProcess(this);
  connect(proc_, &QProcess::readyReadStandardOutput, [this] {
    emit stage(QString::fromUtf8(proc_->readAllStandardOutput()));
  });
  connect(proc_, &QProcess::readyReadStandardError, [this] {
    emit stage(QString::fromUtf8(proc_->readAllStandardError()));
  });
  connect(proc_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
          this, &PnProc::on_finished);

  // default CLI location: sibling of the repo root build output
  QString def = PNRECOMP_DEFAULT_PATH;
  if (!QFile::exists(def)) {
    QString fromPath = QStandardPaths::findExecutable("pnrecomp");
    if (!fromPath.isEmpty()) def = fromPath;
  }
  cli_ = def;
}

void PnProc::set_cli_path(const QString& p) { cli_ = p; }

void PnProc::run(const QStringList& args) {
  if (proc_->state() != QProcess::NotRunning) {
    emit finished(false, "a CLI job is already running");
    return;
  }
  emit stage("> " + cli_ + " " + args.join(' '));
  proc_->start(cli_, args);
}

void PnProc::analyze(const QString& binary, const QString& profile) {
  pending_kind_ = "analyze";
  run({"analyze", binary, "--json", "--profile", profile});
}

void PnProc::recomp(const QString& binary, const QString& outdir,
                    const QString& profile) {
  pending_kind_ = "recomp";
  run({"recomp", binary, "-o", outdir, "--profile", profile});
}

void PnProc::package_apk(const QString& recomp_dir, const QString& name) {
  pending_kind_ = "package";
  run({"package", recomp_dir, "--target", "apk", "--name", name});
}

void PnProc::package_native(const QString& recomp_dir) {
  pending_kind_ = "package";
  run({"package", recomp_dir, "--target", "native"});
}

void PnProc::run_fallback(const QString& binary, quint64 max_cycles) {
  pending_kind_ = "run";
  run({"run-fallback", binary, "--max-cycles", QString::number(max_cycles)});
}

void PnProc::report(const QString& binary) {
  pending_kind_ = "report";
  run({"report", binary});
}

void PnProc::stop() {
  if (proc_->state() != QProcess::NotRunning) proc_->kill();
}

void PnProc::on_finished(int code, QProcess::ExitStatus st) {
  if (st != QProcess::NormalExit) {
    emit finished(false, "process crashed");
    return;
  }
  if (pending_kind_ == "analyze") {
    QByteArray out = proc_->readAllStandardOutput();
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(out, &err);
    if (err.error == QJsonParseError::NoError && doc.isObject())
      emit json_ready(doc.object());
  }
  emit finished(code == 0, code == 0 ? "done" : "exit code " + QString::number(code));
}

}  // namespace pnui
