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

#ifndef MODELSOURCEPATHCACHE_H
#define MODELSOURCEPATHCACHE_H

#include <QString>

class LibraryTreeItem;

class ModelSourcePathCache
{
public:
  static void writeCache(LibraryTreeItem *pLibraryTreeItem);
  static void registerImportedFMU(const QString &generatedModelFileName, const QString &fmuFileName);

private:
  static QString cacheFileName(LibraryTreeItem *pLibraryTreeItem);
  static QString fmuRegistryFileName(const QString &modelFileName);
  static QString importedFMUPath(const QString &className, const QString &modelFileName, const QString &ownerModelFileName);
  static QString findImportedFMUByConvention(const QString &className, const QString &modelFileName, const QString &ownerModelFileName);
};

#endif // MODELSOURCEPATHCACHE_H
