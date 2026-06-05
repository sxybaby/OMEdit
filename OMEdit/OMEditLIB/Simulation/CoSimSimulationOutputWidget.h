/*
 * This file is part of OpenModelica.
 */

#ifndef COSIMSIMULATIONOUTPUTWIDGET_H
#define COSIMSIMULATIONOUTPUTWIDGET_H

#include "Simulation/SimulationOptions.h"

#include <QDateTime>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QWidget>

class CoSimSimulationOutputWidget : public QWidget
{
  Q_OBJECT
public:
  CoSimSimulationOutputWidget(const SimulationOptions &simulationOptions, const QString &topologyFileName, QWidget *pParent = 0);
  ~CoSimSimulationOutputWidget();

  void start();
  bool isRunning() const {return mIsRunning;}
  static bool hasRunnableTopology(const QString &topologyFileName);

signals:
  void updateText(const QString &text);
  void updateProgressBar(QProgressBar *pProgressBar);

private slots:
  void processStarted();
  void readStandardOutput();
  void readStandardError();
  void processError(QProcess::ProcessError error);
  void processFinished(int exitCode, QProcess::ExitStatus exitStatus);
  void cancelSimulation();

private:
  QString runnerFileName() const;
  QString resultFileName() const;
  QString plotResultFileName() const;
  bool buildCanvasNativeComponentFMUs(QString *resolvedTopologyFileName);
  void appendOutput(const QString &text);
  void appendProcessOutput(const QString &text, bool standardError);
  void flushProcessOutputBuffer(QString *pBuffer, bool standardError);
  void addProcessOutputMessage(const QString &text, bool standardError);
  void finishWithMessage(const QString &message, bool success);

  SimulationOptions mSimulationOptions;
  QString mTopologyFileName;
  QString mStandardOutputBuffer;
  QString mStandardErrorBuffer;
  QProgressBar *mpProgressBar;
  QPushButton *mpCancelButton;
  QPlainTextEdit *mpOutputTextBox;
  QProcess *mpProcess;
  bool mIsRunning;
  bool mKilled;
  QDateTime mResultFileLastModifiedDateTime;
};

#endif // COSIMSIMULATIONOUTPUTWIDGET_H
