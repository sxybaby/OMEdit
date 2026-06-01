/*
 * This file is part of OpenModelica.
 */

#ifndef COSIMFMUIMPORT_H
#define COSIMFMUIMPORT_H

#include <QString>

class CoSimFMUImport
{
public:
  static bool importCoSimulationFMU(const QString &fmuFileName, const QString &outputDirectory, const QString &modelName,
                                    bool generateInputConnectors, bool generateOutputConnectors, QString *modelicaFileName,
                                    QString *errorString);
};

#endif // COSIMFMUIMPORT_H
