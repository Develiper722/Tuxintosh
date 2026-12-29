// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>
class ClipboardShare : public QObject {
  Q_OBJECT
 public:
  explicit ClipboardShare(QObject* parent = nullptr);
  static QString folderIn(const QString& root);
  void start(const QString& folder);
  void stop();
  bool active() const { return !folder_.isEmpty(); }
 signals:
  void shared(bool toGuest, qsizetype bytes);
 private:
  void fromHost();
  void fromGuest();
  QFileSystemWatcher watcher_;
  QTimer retry_;
  QString folder_, last_;
  bool rich_=false, applying_=false;
  quint64 lastWrite_=0;
};
