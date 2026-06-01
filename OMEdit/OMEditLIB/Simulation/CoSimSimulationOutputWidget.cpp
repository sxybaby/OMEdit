/*
 * This file is part of OpenModelica.
 */

#include "Simulation/CoSimSimulationOutputWidget.h"
#include "Simulation/SimulationDialog.h"
#include "MainWindow.h"
#include "Modeling/MessagesWidget.h"
#include "Options/OptionsDialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcessEnvironment>

namespace {

QString coSimPythonPackageDirectoryName()
{
  return QStringLiteral("eco") + QStringLiteral("spy");
}

QString cosimPyDirectory()
{
#ifdef OMEDIT_COSIMPY_DIR
  const QString configuredDirectory = QStringLiteral(OMEDIT_COSIMPY_DIR);
  if (QFileInfo::exists(configuredDirectory + "/omedit_cosim_runner.py")) {
    return configuredDirectory;
  }
#endif

  const QString packageDirectoryName = coSimPythonPackageDirectoryName();
  const QStringList candidateDirectories = {
    QDir::current().absoluteFilePath(packageDirectoryName),
    QCoreApplication::applicationDirPath() + "/" + packageDirectoryName,
    QCoreApplication::applicationDirPath() + "/../" + packageDirectoryName,
    QCoreApplication::applicationDirPath() + "/../../" + packageDirectoryName,
    QCoreApplication::applicationDirPath() + "/../../../" + packageDirectoryName,
    "/home/cai/project/OMEdit/" + packageDirectoryName,
    "/home/cai/project/OMEdit_win/" + packageDirectoryName
  };
  for (const QString &candidateDirectory : candidateDirectories) {
    if (QFileInfo::exists(candidateDirectory + "/omedit_cosim_runner.py")) {
      return QFileInfo(candidateDirectory).absoluteFilePath();
    }
  }
  return "";
}

bool shouldForwardStandardOutputMessage(const QString &message)
{
  return message.startsWith("COSIM topology:", Qt::CaseInsensitive)
      || message.startsWith("COSIM result:", Qt::CaseInsensitive)
      || message.startsWith("COSIM plot result:", Qt::CaseInsensitive)
      || message.startsWith("adding model ", Qt::CaseInsensitive)
      || message.startsWith("converting native model ", Qt::CaseInsensitive)
      || message.startsWith("using cached FMU ", Qt::CaseInsensitive)
      || message.startsWith("generated FMI 2.0 CS FMU ", Qt::CaseInsensitive)
      || message.startsWith("added parameter set ", Qt::CaseInsensitive)
      || message.startsWith("no parameter overrides", Qt::CaseInsensitive)
      || message.startsWith("COSIM simulation finished", Qt::CaseInsensitive)
      || message.startsWith("[") && message.contains("[cosim]", Qt::CaseInsensitive);
}

}

CoSimSimulationOutputWidget::CoSimSimulationOutputWidget(const SimulationOptions &simulationOptions, const QString &topologyFileName, QWidget *pParent)
  : QWidget(pParent),
    mSimulationOptions(simulationOptions),
    mTopologyFileName(topologyFileName),
    mpProgressBar(new QProgressBar),
    mpCancelButton(new QPushButton(tr("Cancel Simulation"))),
    mpOutputTextBox(new QPlainTextEdit),
    mpProcess(0),
    mIsRunning(false),
    mKilled(false)
{
  mpProgressBar->setRange(0, 0);
  mpProgressBar->setAlignment(Qt::AlignHCenter);
  mpOutputTextBox->setReadOnly(true);
  mpCancelButton->setEnabled(false);
  connect(mpCancelButton, SIGNAL(clicked()), SLOT(cancelSimulation()));

  QGridLayout *pMainLayout = new QGridLayout;
  pMainLayout->setContentsMargins(5, 5, 5, 5);
  pMainLayout->addWidget(new QLabel(tr("COSIM Simulation")), 0, 0);
  pMainLayout->addWidget(mpProgressBar, 0, 1);
  pMainLayout->addWidget(mpCancelButton, 0, 2);
  pMainLayout->addWidget(mpOutputTextBox, 1, 0, 1, 3);
  setLayout(pMainLayout);
}

CoSimSimulationOutputWidget::~CoSimSimulationOutputWidget()
{
  if (mpProcess && mIsRunning) {
    mpProcess->kill();
    mpProcess->deleteLater();
  }
}

bool CoSimSimulationOutputWidget::hasRunnableTopology(const QString &topologyFileName)
{
  QFile file(topologyFileName);
  if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
    return false;
  }

  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    return false;
  }

  const QJsonArray components = document.object().value("components").toArray();
  return !components.isEmpty();
}

void CoSimSimulationOutputWidget::start()
{
  const QString runner = runnerFileName();
  if (runner.isEmpty()) {
    finishWithMessage(tr("COSIM runner was not found. Expected %1/omedit_cosim_runner.py.")
                      .arg(coSimPythonPackageDirectoryName()), false);
    return;
  }

  mpProcess = new QProcess(this);
  mpProcess->setWorkingDirectory(mSimulationOptions.getWorkingDirectory());
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  const QString cosimpyDir = QFileInfo(runner).absolutePath();
  const QString repositoryRoot = QFileInfo(cosimpyDir).absoluteDir().absolutePath();
  const QString pythonPath = environment.value("PYTHONPATH");
  environment.insert("PYTHONPATH", pythonPath.isEmpty() ? repositoryRoot : repositoryRoot + QDir::listSeparator() + pythonPath);
  environment.insert("PYTHONUNBUFFERED", "1");
  mpProcess->setProcessEnvironment(environment);

  connect(mpProcess, SIGNAL(started()), SLOT(processStarted()));
  connect(mpProcess, SIGNAL(readyReadStandardOutput()), SLOT(readStandardOutput()));
  connect(mpProcess, SIGNAL(readyReadStandardError()), SLOT(readStandardError()));
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0)
  connect(mpProcess, SIGNAL(errorOccurred(QProcess::ProcessError)), SLOT(processError(QProcess::ProcessError)));
#else
  connect(mpProcess, SIGNAL(error(QProcess::ProcessError)), SLOT(processError(QProcess::ProcessError)));
#endif
  connect(mpProcess, SIGNAL(finished(int,QProcess::ExitStatus)), SLOT(processFinished(int,QProcess::ExitStatus)));

  const QString resultFile = resultFileName();
  const QString plotResultFile = plotResultFileName();
  if (QFileInfo::exists(plotResultFile)) {
    mResultFileLastModifiedDateTime = QFileInfo(plotResultFile).lastModified();
  }

  QStringList arguments;
  arguments << "-u"
            << runner
            << "--model-file" << mSimulationOptions.getFileName()
            << "--class-name" << mSimulationOptions.getClassName()
            << "--start-time" << mSimulationOptions.getStartTime()
            << "--stop-time" << mSimulationOptions.getStopTime()
            << "--step-size" << QString::number(mSimulationOptions.getStepSize(), 'g', 16)
            << "--result-file" << resultFile
            << "--plot-result-file" << plotResultFile
            << "--log-level" << "info";
  if (!mTopologyFileName.isEmpty()) {
    arguments << "--source-cache" << mTopologyFileName;
  }

  appendOutput(tr("Starting COSIM simulation.\nRunner: %1\n").arg(runner));
  mpProcess->start("python3", arguments);
}

QString CoSimSimulationOutputWidget::runnerFileName() const
{
  const QString cosimpyDir = cosimPyDirectory();
  return cosimpyDir.isEmpty() ? "" : cosimpyDir + "/omedit_cosim_runner.py";
}

QString CoSimSimulationOutputWidget::resultFileName() const
{
  QString resultFile = mSimulationOptions.getFullResultFileName();
  if (!resultFile.endsWith(".csv", Qt::CaseInsensitive)) {
    resultFile = QFileInfo(resultFile).completeBaseName() + ".csv";
  }
  return QDir(mSimulationOptions.getWorkingDirectory()).absoluteFilePath(resultFile);
}

QString CoSimSimulationOutputWidget::plotResultFileName() const
{
  QFileInfo resultFileInfo(resultFileName());
  return resultFileInfo.absoluteDir().absoluteFilePath(resultFileInfo.completeBaseName() + "_omedit_plot.csv");
}

void CoSimSimulationOutputWidget::appendOutput(const QString &text)
{
  mpOutputTextBox->moveCursor(QTextCursor::End);
  mpOutputTextBox->insertPlainText(text);
  mpOutputTextBox->moveCursor(QTextCursor::End);
}

void CoSimSimulationOutputWidget::appendProcessOutput(const QString &text, bool standardError)
{
  appendOutput(text);

  QString *pBuffer = standardError ? &mStandardErrorBuffer : &mStandardOutputBuffer;
  pBuffer->append(text);

  while (true) {
    int newlineIndex = pBuffer->indexOf('\n');
    if (newlineIndex < 0) {
      break;
    }

    const QString line = pBuffer->left(newlineIndex);
    pBuffer->remove(0, newlineIndex + 1);
    addProcessOutputMessage(line, standardError);
  }
}

void CoSimSimulationOutputWidget::flushProcessOutputBuffer(QString *pBuffer, bool standardError)
{
  if (pBuffer->isEmpty()) {
    return;
  }

  addProcessOutputMessage(*pBuffer, standardError);
  pBuffer->clear();
}

void CoSimSimulationOutputWidget::addProcessOutputMessage(const QString &text, bool standardError)
{
  const QString message = QString(text).trimmed();
  if (message.isEmpty()) {
    return;
  }

  QString errorLevel = standardError ? Helper::errorLevel : Helper::notificationLevel;
  if (!standardError && message.startsWith("warning:", Qt::CaseInsensitive)) {
    errorLevel = Helper::warningLevel;
  }
  if (!standardError && errorLevel != Helper::warningLevel && !shouldForwardStandardOutputMessage(message)) {
    return;
  }

  MessagesWidget::instance()->addGUIMessage(MessageItem(MessageItem::Modelica, message, Helper::scriptingKind, errorLevel));
}

void CoSimSimulationOutputWidget::finishWithMessage(const QString &message, bool success)
{
  appendOutput(message + "\n");
  mpProgressBar->setRange(0, 1);
  mpProgressBar->setValue(success ? 1 : 0);
  mpCancelButton->setEnabled(false);
  emit updateText(message);
  MessagesWidget::instance()->addGUIMessage(MessageItem(MessageItem::Modelica, message, Helper::scriptingKind,
                                                        success ? Helper::notificationLevel : Helper::errorLevel));
}

void CoSimSimulationOutputWidget::processStarted()
{
  mIsRunning = true;
  mpCancelButton->setEnabled(true);
  emit updateProgressBar(mpProgressBar);
  emit updateText(tr("COSIM simulation of %1 started.").arg(mSimulationOptions.getClassName()));
}

void CoSimSimulationOutputWidget::readStandardOutput()
{
  appendProcessOutput(QString::fromLocal8Bit(mpProcess->readAllStandardOutput()), false);
}

void CoSimSimulationOutputWidget::readStandardError()
{
  appendProcessOutput(QString::fromLocal8Bit(mpProcess->readAllStandardError()), true);
}

void CoSimSimulationOutputWidget::processError(QProcess::ProcessError error)
{
  Q_UNUSED(error);
  appendOutput(mpProcess ? mpProcess->errorString() + "\n" : tr("COSIM process error.\n"));
}

void CoSimSimulationOutputWidget::processFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
  if (mpProcess) {
    readStandardOutput();
    readStandardError();
  }
  flushProcessOutputBuffer(&mStandardOutputBuffer, false);
  flushProcessOutputBuffer(&mStandardErrorBuffer, true);
  mIsRunning = false;
  const bool success = !mKilled && exitStatus == QProcess::NormalExit && exitCode == 0;
  const QString message = success
      ? tr("COSIM simulation of %1 finished. Result file: %2. Plot result file: %3")
            .arg(mSimulationOptions.getClassName(), resultFileName(), plotResultFileName())
      : tr("COSIM simulation of %1 failed. Exit code: %2").arg(mSimulationOptions.getClassName()).arg(exitCode);
  finishWithMessage(message, success);
  if (success) {
    MainWindow::instance()->getSimulationDialog()->cosimSimulationProcessFinished(mSimulationOptions, plotResultFileName(), mResultFileLastModifiedDateTime);
  }
}

void CoSimSimulationOutputWidget::cancelSimulation()
{
  mKilled = true;
  if (mpProcess && mIsRunning) {
    mpProcess->kill();
  }
}
