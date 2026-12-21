// SPDX-License-Identifier: GPL-3.0-or-later
// pnrecomp CLI process wrapper: drives the same pipeline as the CLI user,
// so GUI and CLI results are guaranteed identical.
#pragma once

#include <QJsonObject>
#include <QProcess>
#include <QString>

namespace pnui {

class PnProc : public QObject {
  Q_OBJECT
 public:
  explicit PnProc(QObject* parent = nullptr);

  void set_cli_path(const QString& p);
  QString cli_path() const { return cli_; }

  void analyze(const QString& binary, const QString& profile);
  void recomp(const QString& binary, const QString& outdir,
              const QString& profile);
  void package_apk(const QString& recomp_dir, const QString& name);
  void package_native(const QString& recomp_dir);
  void run_fallback(const QString& binary, quint64 max_cycles);
  void report(const QString& binary);
  void stop();

 signals:
  void stage(const QString& message);
  void finished(bool ok, const QString& summary);
  void json_ready(const QJsonObject& manifest);

 private:
  void run(const QStringList& args);
  void on_finished(int code, QProcess::ExitStatus st);

  QString cli_;
  QProcess* proc_ = nullptr;
  QString pending_kind_;
};

}  // namespace pnui
