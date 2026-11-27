/*
 * This file is part of OpenModelica.
 */

#include "Simulation/CoSimSimulationOutputWidget.h"
#include "Simulation/SimulationDialog.h"
#include "MainWindow.h"
#include "Modeling/MessagesWidget.h"
#include "OMC/OMCProxy.h"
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
#include <QRegularExpression>

namespace {

bool shouldForwardStandardOutputMessage(const QString &message)
{
  return message.startsWith("COSIM topology:", Qt::CaseInsensitive)
      || message.startsWith("COSIM result:", Qt::CaseInsensitive)
      || message.startsWith("COSIM plot result:", Qt::CaseInsensitive)
      || message.startsWith("COSIM algorithm:", Qt::CaseInsensitive)
      || message.startsWith("COSIM FMU order:", Qt::CaseInsensitive)
      || message.startsWith("adding model ", Qt::CaseInsensitive)
      || message.startsWith("converting native model ", Qt::CaseInsensitive)
      || message.startsWith("using cached FMU ", Qt::CaseInsensitive)
      || message.startsWith("generated FMI 2.0 CS FMU ", Qt::CaseInsensitive)
      || message.startsWith("added parameter set ", Qt::CaseInsensitive)
      || message.startsWith("no parameter overrides", Qt::CaseInsensitive)
      || message.startsWith("COSIM simulation finished", Qt::CaseInsensitive)
      || message.startsWith("[") && message.contains("[cosim]", Qt::CaseInsensitive);
}

QString sanitizeIdentifier(const QString &name, const QString &fallback)
{
  QString result = name;
  result.replace(QRegularExpression("[^A-Za-z0-9_]"), "_");
  result.replace(QRegularExpression("_+"), "_");
  if (result.isEmpty()) {
    result = fallback;
  }
  if (!result.at(0).isLetter() && result.at(0) != '_') {
    result.prepend('_');
  }
  return result;
}

QString simpleClassName(const QString &className)
{
  const int dotIndex = className.lastIndexOf('.');
  return dotIndex >= 0 ? className.mid(dotIndex + 1) : className;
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
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  QStringList runnerPaths;
  const QStringList customRunnerPaths = {
    // Edit these script paths in priority order.
    // QStringLiteral("/path/to/custom_runner.py"),
    QStringLiteral("ecospy/omedit_cosim_runner.py"),
  };
  const QString applicationDir = QCoreApplication::applicationDirPath();
  const QStringList candidateRoots = {
    QDir::currentPath(),
    applicationDir,
    applicationDir + "/..",
    applicationDir + "/../..",
    applicationDir + "/../../.."
  };
  for (const QString &path : customRunnerPaths) {
    if (QDir::isAbsolutePath(path)) {
      runnerPaths << path;
    } else {
      for (const QString &root : candidateRoots) {
        runnerPaths << QDir::cleanPath(QDir(root).absoluteFilePath(path));
      }
    }
  }

  const QString unisymHome = environment.value("UNISYMHOME");
  QString unisymRunner;
  if (!unisymHome.isEmpty()) {
    unisymRunner = QDir::cleanPath(QDir(unisymHome).absoluteFilePath("omedit_cosim_runner_nova723.py"));
    runnerPaths << unisymRunner;
  }
  runnerPaths.removeDuplicates();

  QString runner;
  for (const QString &path : runnerPaths) {
    const QFileInfo candidate(path);
    if (candidate.isFile()) {
      runner = candidate.absoluteFilePath();
      break;
    }
  }
  if (runner.isEmpty()) {
    const QString message = runnerPaths.isEmpty()
        ? tr("Set UNISYMHOME or add a COSIM runner path.")
        : tr("COSIM runner was not found in the following paths.\n%1").arg(runnerPaths.join('\n'));
    finishWithMessage(message, false);
    return;
  }

  const QDir runnerDirectory = QFileInfo(runner).absoluteDir();
  if (runner != unisymRunner && runnerDirectory.dirName() == QStringLiteral("ecospy")) {
    const QString repositoryRoot = QDir::cleanPath(runnerDirectory.absoluteFilePath(".."));
    const QString pythonPath = environment.value("PYTHONPATH");
    environment.insert("PYTHONPATH", pythonPath.isEmpty() ? repositoryRoot : repositoryRoot + QDir::listSeparator() + pythonPath);
  }

  mpProcess = new QProcess(this);
  mpProcess->setWorkingDirectory(mSimulationOptions.getWorkingDirectory());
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

  QString sourceCacheFileName = mTopologyFileName;
  if (!buildCanvasNativeComponentFMUs(&sourceCacheFileName)) {
    return;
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
  const QString algorithm = mSimulationOptions.getCoSimulationAlgorithm();
  if (algorithm != QStringLiteral("fixed_step")) {
    arguments << "--algorithm" << algorithm;
  }
  if (!sourceCacheFileName.isEmpty()) {
    arguments << "--source-cache" << sourceCacheFileName;
  }

  appendOutput(tr("Starting COSIM simulation.\nRunner: %1\n").arg(runner));
  mpProcess->start("python3", arguments);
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

bool CoSimSimulationOutputWidget::buildCanvasNativeComponentFMUs(QString *resolvedTopologyFileName)
{
  if (!resolvedTopologyFileName || mTopologyFileName.isEmpty()) {
    return true;
  }

  QFile topologyFile(mTopologyFileName);
  if (!topologyFile.exists()) {
    return true;
  }
  if (!topologyFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
    finishWithMessage(tr("Unable to read COSIM source cache %1.").arg(mTopologyFileName), false);
    return false;
  }

  QJsonParseError parseError;
  QJsonDocument topologyDocument = QJsonDocument::fromJson(topologyFile.readAll(), &parseError);
  topologyFile.close();
  if (parseError.error != QJsonParseError::NoError || !topologyDocument.isObject()) {
    finishWithMessage(tr("Invalid COSIM source cache %1.").arg(mTopologyFileName), false);
    return false;
  }

  QJsonObject rootObject = topologyDocument.object();
  QJsonArray components = rootObject.value("components").toArray();
  if (components.isEmpty()) {
    return true;
  }

  const QFileInfo topologyFileInfo(mTopologyFileName);
  const QString cacheRoot = topologyFileInfo.absoluteDir().absoluteFilePath(".cosim-cache");
  OMCProxy *pOMCProxy = MainWindow::instance()->getOMCProxy();
  const QString originalWorkingDirectory = pOMCProxy->changeDirectory();
  bool changed = false;

  for (int i = 0; i < components.size(); ++i) {
    QJsonObject componentObject = components.at(i).toObject();
    if (componentObject.value("source").toString() != QStringLiteral("native-model")) {
      continue;
    }

    const QString componentName = componentObject.value("name").toString();
    const QString className = componentObject.value("className").toString();
    if (componentName.isEmpty() || className.isEmpty()) {
      pOMCProxy->changeDirectory(originalWorkingDirectory);
      finishWithMessage(tr("COSIM native component is missing name or className."), false);
      return false;
    }

    const QString componentCacheDir = QDir(cacheRoot).absoluteFilePath(sanitizeIdentifier(componentName, QStringLiteral("component")));
    if (!QDir().mkpath(componentCacheDir)) {
      pOMCProxy->changeDirectory(originalWorkingDirectory);
      finishWithMessage(tr("Unable to create COSIM FMU cache directory %1.").arg(componentCacheDir), false);
      return false;
    }

    const QString fileNamePrefix = sanitizeIdentifier(QString("%1_%2").arg(componentName, simpleClassName(className)), QStringLiteral("model"));
    const QString expectedFMUFileName = QDir(componentCacheDir).absoluteFilePath(fileNamePrefix + ".fmu");
    if (QFileInfo::exists(expectedFMUFileName)) {
      QFile::remove(expectedFMUFileName);
    }

    appendOutput(tr("building canvas native component FMU with frontend OMC %1: %2\n").arg(componentName, className));
    pOMCProxy->changeDirectory(componentCacheDir);
    const QString fmuFileName = pOMCProxy->buildModelFMU(className,
                                                         QStringLiteral("2.0"),
                                                         QStringLiteral("cs"),
                                                         fileNamePrefix,
                                                         QList<QString>() << QStringLiteral("dynamic"),
                                                         true);
    QString resolvedFMUFileName = fmuFileName;
    if (!resolvedFMUFileName.isEmpty() && QFileInfo(resolvedFMUFileName).isRelative()) {
      resolvedFMUFileName = QDir(componentCacheDir).absoluteFilePath(resolvedFMUFileName);
    }
    if (!QFileInfo::exists(resolvedFMUFileName) && QFileInfo::exists(expectedFMUFileName)) {
      resolvedFMUFileName = expectedFMUFileName;
    }
    if (!QFileInfo::exists(resolvedFMUFileName)) {
      pOMCProxy->changeDirectory(originalWorkingDirectory);
      finishWithMessage(tr("Frontend OMC buildModelFMU finished for %1, but no FMU was produced in %2.")
                        .arg(className, componentCacheDir), false);
      return false;
    }

    componentObject.insert("fmuPath", QFileInfo(resolvedFMUFileName).absoluteFilePath());
    componentObject.insert("source", QStringLiteral("imported-fmu"));
    components.replace(i, componentObject);
    changed = true;
  }

  pOMCProxy->changeDirectory(originalWorkingDirectory);
  if (!changed) {
    return true;
  }

  rootObject.insert("components", components);
  const QString resolvedFileName = topologyFileInfo.absoluteDir().absoluteFilePath(
      QString("%1.resolved.cosim.json").arg(topologyFileInfo.completeBaseName()));
  QFile resolvedFile(resolvedFileName);
  if (!resolvedFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    pOMCProxy->changeDirectory(originalWorkingDirectory);
    finishWithMessage(tr("Unable to write resolved COSIM source cache %1.").arg(resolvedFileName), false);
    return false;
  }
  resolvedFile.write(QJsonDocument(rootObject).toJson(QJsonDocument::Indented));
  resolvedFile.close();

  *resolvedTopologyFileName = resolvedFileName;
  return true;
}

void CoSimSimulationOutputWidget::appendOutput(const QString &text)
{
  mpOutputTextBox->moveCursor(QTextCursor::End);
  mpOutputTextBox->insertPlainText(text);
  mpOutputTextBox->moveCursor(QTextCursor::End);
}

void CoSimSimulationOutputWidget::appendProcessOutput(const QString &text, bool standardError)
{
  QString *pBuffer = standardError ? &mStandardErrorBuffer : &mStandardOutputBuffer;
  pBuffer->append(text);

  while (true) {
    int newlineIndex = pBuffer->indexOf('\n');
    if (newlineIndex < 0) {
      break;
    }

    const QString line = pBuffer->left(newlineIndex + 1);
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
  const QString progressPrefix = QStringLiteral("COSIM progress: ");
  if (!standardError && message.startsWith(progressPrefix)) {
    bool ok = false;
    const int percent = message.mid(progressPrefix.size()).toInt(&ok);
    if (ok && percent >= 0 && percent < 100) {
      if (!mKilled && (mpProgressBar->maximum() == 0 || percent > mpProgressBar->value())) {
        mpProgressBar->setRange(0, 100);
        mpProgressBar->setValue(percent);
        emit updateProgressBar(mpProgressBar);
      }
      return;
    }
  }
  appendOutput(text);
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
  if (mpProgressBar->maximum() == 0) {
    mpProgressBar->setRange(0, 100);
    mpProgressBar->setValue(0);
  }
  if (success) {
    mpProgressBar->setValue(100);
  }
  mpCancelButton->setEnabled(false);
  emit updateProgressBar(mpProgressBar);
  emit updateText(message);
  MessagesWidget::instance()->addGUIMessage(MessageItem(MessageItem::Modelica, message, Helper::scriptingKind,
                                                        (success || mKilled) ? Helper::notificationLevel : Helper::errorLevel));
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
  if (mKilled && error == QProcess::Crashed) {
    return;
  }
  if (error == QProcess::FailedToStart) {
    finishWithMessage(mpProcess->errorString(), false);
    return;
  }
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
  QString message;
  if (success) {
    message = tr("COSIM simulation of %1 finished. Result file: %2. Plot result file: %3")
                  .arg(mSimulationOptions.getClassName(), resultFileName(), plotResultFileName());
  } else if (mKilled) {
    message = tr("COSIM simulation of %1 stopped.").arg(mSimulationOptions.getClassName());
  } else {
    message = tr("COSIM simulation of %1 failed. Exit code: %2").arg(mSimulationOptions.getClassName()).arg(exitCode);
  }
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
