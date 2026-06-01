/*
 * This file is part of OpenModelica.
 *
 * Copyright (c) 1998-CurrentYear, Open Source Modelica Consortium (OSMC),
 * c/o Linköpings universitet, Department of Computer and Information Science,
 * SE-58183 Linköping, Sweden.
 *
 * All rights reserved.
 *
 * THIS PROGRAM IS PROVIDED UNDER THE TERMS OF GPL VERSION 3 LICENSE OR
 * THIS OSMC PUBLIC LICENSE (OSMC-PL) VERSION 1.2.
 * ANY USE, REPRODUCTION OR DISTRIBUTION OF THIS PROGRAM CONSTITUTES
 * RECIPIENT'S ACCEPTANCE OF THE OSMC PUBLIC LICENSE OR THE GPL VERSION 3,
 * ACCORDING TO RECIPIENTS CHOICE.
 *
 * See the full OSMC Public License conditions for more details.
 */

#include "ModelSourcePathCache.h"
#include "Element/Element.h"
#include "MainWindow.h"
#include "Modeling/LibraryTreeWidget.h"
#include "OMC/OMCProxy.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegExp>

static const char *SOURCE_NATIVE_MODEL = "native-model";
static const char *SOURCE_IMPORTED_FMU = "imported-fmu";
static const char *FMU_REGISTRY_FILE = ".omedit-fmu-source-paths.json";

void ModelSourcePathCache::writeCache(LibraryTreeItem *pLibraryTreeItem)
{
  if (!pLibraryTreeItem || !pLibraryTreeItem->isModelica()) {
    return;
  }

  OMCProxy *pOMCProxy = MainWindow::instance()->getOMCProxy();
  const QString ownerModelFileName = pOMCProxy->getSourceFile(pLibraryTreeItem->getNameStructure());
  const QString outputFileName = cacheFileName(pLibraryTreeItem);
  if (outputFileName.isEmpty()) {
    return;
  }

  QJsonArray components;
  const QList<ElementInfo> componentInfos = pOMCProxy->getElements(pLibraryTreeItem->getNameStructure());
  foreach (const ElementInfo &componentInfo, componentInfos) {
    const QString className = componentInfo.getClassName();
    const QString modelFileName = pOMCProxy->getSourceFile(className);
    const QString fmuFileName = importedFMUPath(className, modelFileName, ownerModelFileName);
    const bool importedFMU = !fmuFileName.isEmpty() || className.endsWith("_FMU");

    QJsonObject componentObject;
    componentObject.insert("className", className);
    componentObject.insert("name", componentInfo.getName());
    if (importedFMU) {
      componentObject.insert("fmuPath", fmuFileName);
      componentObject.insert("source", SOURCE_IMPORTED_FMU);
    } else {
      componentObject.insert("moPath", modelFileName);
      componentObject.insert("source", SOURCE_NATIVE_MODEL);
    }
    components.append(componentObject);
  }

  QJsonObject rootObject;
  rootObject.insert("components", components);
  rootObject.insert("modelName", pLibraryTreeItem->getNameStructure());

  QFile outputFile(outputFileName);
  if (outputFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    outputFile.write(QJsonDocument(rootObject).toJson(QJsonDocument::Indented));
    outputFile.close();
  }
}

void ModelSourcePathCache::registerImportedFMU(const QString &generatedModelFileName, const QString &fmuFileName)
{
  const QFileInfo generatedModelFileInfo(generatedModelFileName);
  if (!generatedModelFileInfo.exists() || generatedModelFileInfo.suffix().compare("mo", Qt::CaseInsensitive) != 0 || fmuFileName.isEmpty()) {
    return;
  }

  const QString registryFileName = fmuRegistryFileName(generatedModelFileName);
  QJsonObject registryObject;
  QFile registryFile(registryFileName);
  if (registryFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
    const QJsonDocument registryDocument = QJsonDocument::fromJson(registryFile.readAll());
    registryFile.close();
    if (registryDocument.isObject()) {
      registryObject = registryDocument.object();
    }
  }

  const QString className = generatedModelFileInfo.completeBaseName();
  const QString absoluteModelFileName = generatedModelFileInfo.absoluteFilePath();
  const QString absoluteFMUFileName = QFileInfo(fmuFileName).absoluteFilePath();
  QJsonArray importsArray = registryObject.value("imports").toArray();
  bool updatedExistingEntry = false;
  for (int i = 0; i < importsArray.size(); ++i) {
    QJsonObject importObject = importsArray.at(i).toObject();
    if (importObject.value("className").toString() == className || importObject.value("moPath").toString() == absoluteModelFileName) {
      importObject.insert("className", className);
      importObject.insert("moPath", absoluteModelFileName);
      importObject.insert("fmuPath", absoluteFMUFileName);
      importsArray.replace(i, importObject);
      updatedExistingEntry = true;
      break;
    }
  }

  if (!updatedExistingEntry) {
    QJsonObject importObject;
    importObject.insert("className", className);
    importObject.insert("moPath", absoluteModelFileName);
    importObject.insert("fmuPath", absoluteFMUFileName);
    importsArray.append(importObject);
  }

  registryObject.insert("imports", importsArray);
  if (registryFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    registryFile.write(QJsonDocument(registryObject).toJson(QJsonDocument::Indented));
    registryFile.close();
  }
}

QString ModelSourcePathCache::cacheFileName(LibraryTreeItem *pLibraryTreeItem)
{
  const QString modelFileName = pLibraryTreeItem->getFileName().isEmpty()
                              ? MainWindow::instance()->getOMCProxy()->getSourceFile(pLibraryTreeItem->getNameStructure())
                              : pLibraryTreeItem->getFileName();
  const QFileInfo modelFileInfo(modelFileName);
  if (modelFileName.isEmpty() || !modelFileInfo.exists()) {
    return "";
  }

  return QDir(modelFileInfo.absolutePath()).absoluteFilePath(QString("%1.cosim.json").arg(pLibraryTreeItem->getNameStructure()));
}

QString ModelSourcePathCache::fmuRegistryFileName(const QString &modelFileName)
{
  const QFileInfo modelFileInfo(modelFileName);
  return QDir(modelFileInfo.absolutePath()).absoluteFilePath(FMU_REGISTRY_FILE);
}

QString ModelSourcePathCache::importedFMUPath(const QString &className, const QString &modelFileName, const QString &ownerModelFileName)
{
  if (modelFileName.isEmpty()) {
    return findImportedFMUByConvention(className, modelFileName, ownerModelFileName);
  }

  QFile registryFile(fmuRegistryFileName(modelFileName));
  if (!registryFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return findImportedFMUByConvention(className, modelFileName, ownerModelFileName);
  }

  const QJsonDocument registryDocument = QJsonDocument::fromJson(registryFile.readAll());
  registryFile.close();
  if (!registryDocument.isObject()) {
    return findImportedFMUByConvention(className, modelFileName, ownerModelFileName);
  }

  const QString absoluteModelFileName = QFileInfo(modelFileName).absoluteFilePath();
  const QJsonArray importsArray = registryDocument.object().value("imports").toArray();
  foreach (const QJsonValue &importValue, importsArray) {
    const QJsonObject importObject = importValue.toObject();
    if (importObject.value("className").toString() == className || importObject.value("moPath").toString() == absoluteModelFileName) {
      return importObject.value("fmuPath").toString();
    }
  }

  return findImportedFMUByConvention(className, modelFileName, ownerModelFileName);
}

QString ModelSourcePathCache::findImportedFMUByConvention(const QString &className, const QString &modelFileName, const QString &ownerModelFileName)
{
  if (!className.endsWith("_FMU")) {
    return "";
  }

  QStringList candidateNames;
  candidateNames.append(className + ".fmu");
  QString baseName = className;
  baseName.remove(QRegExp("_(me|cs)_FMU$", Qt::CaseInsensitive));
  if (baseName != className) {
    candidateNames.append(baseName + ".fmu");
  }

  QStringList candidateDirs;
  if (!ownerModelFileName.isEmpty()) {
    candidateDirs.append(QFileInfo(ownerModelFileName).absolutePath());
  }
  if (!modelFileName.isEmpty()) {
    candidateDirs.append(QFileInfo(modelFileName).absolutePath());
  }

  candidateDirs.removeDuplicates();
  foreach (const QString &candidateDir, candidateDirs) {
    foreach (const QString &candidateName, candidateNames) {
      const QString candidateFileName = QDir(candidateDir).absoluteFilePath(candidateName);
      if (QFileInfo::exists(candidateFileName)) {
        return candidateFileName;
      }
    }
  }

  return "";
}
