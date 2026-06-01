/*
 * This file is part of OpenModelica.
 */

#include "FMI/CoSimFMUImport.h"

#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>
#include <QtGlobal>
#include <QtEndian>

#include <cstring>
#include <zlib.h>

namespace {
struct FmuVariable
{
  QString name;
  QString type;
  QString declaredType;
  QString causality;
  QString variability;
  QString initial;
  QString valueReference;
  QString description;
  QString start;
  QString unit;
  QString displayUnit;
  QString min;
  QString max;
  QString nominal;
  bool hasDimensions = false;
};

struct FmuTypeDefinition
{
  QString type;
  QString unit;
  QString displayUnit;
  QString min;
  QString max;
  QString nominal;
};

quint16 readUInt16(const QByteArray &data, int offset)
{
  return qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(data.constData() + offset));
}

quint32 readUInt32(const QByteArray &data, int offset)
{
  return qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(data.constData() + offset));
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

QString uniqueIdentifier(const QString &name, QSet<QString> *usedNames)
{
  QString candidate = sanitizeIdentifier(name, "variable");
  QString unique = candidate;
  int index = 1;
  while (usedNames->contains(unique)) {
    unique = QString("%1_%2").arg(candidate).arg(index++);
  }
  usedNames->insert(unique);
  return unique;
}

QString elementName(const QDomElement &element)
{
  if (!element.localName().isEmpty()) {
    return element.localName();
  }
  return element.tagName().section(':', -1);
}

bool hasChildElement(const QDomElement &element, const QString &name)
{
  for (QDomNode child = element.firstChild(); !child.isNull(); child = child.nextSibling()) {
    const QDomElement childElement = child.toElement();
    if (!childElement.isNull() && elementName(childElement) == name) {
      return true;
    }
  }
  return false;
}

QDomElement firstChildElementByName(const QDomElement &element, const QString &name)
{
  for (QDomNode child = element.firstChild(); !child.isNull(); child = child.nextSibling()) {
    const QDomElement childElement = child.toElement();
    if (!childElement.isNull() && elementName(childElement) == name) {
      return childElement;
    }
  }
  return QDomElement();
}

QDomElement firstChildElementByNames(const QDomElement &element, const QSet<QString> &names)
{
  for (QDomNode child = element.firstChild(); !child.isNull(); child = child.nextSibling()) {
    const QDomElement childElement = child.toElement();
    if (!childElement.isNull() && names.contains(elementName(childElement))) {
      return childElement;
    }
  }
  return QDomElement();
}

bool isFmi3IntegerType(const QString &type)
{
  return type == "Int8" || type == "UInt8" || type == "Int16" || type == "UInt16" || type == "Int32" || type == "UInt32"
         || type == "Int64" || type == "UInt64";
}

bool isSupportedScalarType(const QString &type)
{
  return type == "Real" || type == "Float32" || type == "Float64" || type == "Integer" || type == "Enumeration"
         || isFmi3IntegerType(type) || type == "Boolean" || type == "String";
}

QString modelicaTypeFor(const QString &type)
{
  if (type == "Integer" || type == "Enumeration" || isFmi3IntegerType(type)) {
    return "Integer";
  } else if (type == "Boolean") {
    return "Boolean";
  } else if (type == "String") {
    return "String";
  }
  return "Real";
}

QString connectorTypeFor(const QString &type, bool input)
{
  const QString modelicaType = modelicaTypeFor(type);
  if (modelicaType == "Boolean") {
    return input ? "Modelica.Blocks.Interfaces.BooleanInput" : "Modelica.Blocks.Interfaces.BooleanOutput";
  } else if (modelicaType == "Integer") {
    return input ? "Modelica.Blocks.Interfaces.IntegerInput" : "Modelica.Blocks.Interfaces.IntegerOutput";
  } else if (modelicaType == "String") {
    return input ? "input String" : "output String";
  }
  return input ? "Modelica.Blocks.Interfaces.RealInput" : "Modelica.Blocks.Interfaces.RealOutput";
}

QString quoteModelicaString(QString value)
{
  value.replace("\\", "\\\\");
  value.replace("\"", "\\\"");
  value.replace("\n", "\\n");
  value.replace("\r", "\\r");
  value.replace("\t", "\\t");
  return QString("\"%1\"").arg(value);
}

bool isFmi2Version(const QString &fmiVersion)
{
  return fmiVersion == "2.0" || fmiVersion.startsWith("2.0.");
}

void setError(QString *errorString, const QString &message)
{
  if (errorString) {
    *errorString = message;
  }
}

bool isCoSimulationModelDescription(const QDomElement &root, const QString &fmiVersion)
{
  if (fmiVersion.startsWith("1.")) {
    const QDomElement implementation = firstChildElementByName(root, "Implementation");
    if (implementation.isNull()) {
      return false;
    }
    return hasChildElement(implementation, "CoSimulation_StandAlone")
           || hasChildElement(implementation, "CoSimulation_Standalone")
           || hasChildElement(implementation, "CoSimulation_Tool");
  }
  return !firstChildElementByName(root, "CoSimulation").isNull();
}

void mergeTypeAttributes(FmuVariable *variable, const FmuTypeDefinition &typeDefinition)
{
  if (variable->unit.isEmpty()) {
    variable->unit = typeDefinition.unit;
  }
  if (variable->displayUnit.isEmpty()) {
    variable->displayUnit = typeDefinition.displayUnit;
  }
  if (variable->min.isEmpty()) {
    variable->min = typeDefinition.min;
  }
  if (variable->max.isEmpty()) {
    variable->max = typeDefinition.max;
  }
  if (variable->nominal.isEmpty()) {
    variable->nominal = typeDefinition.nominal;
  }
}

void readTypeAttributes(const QDomElement &typeElement, FmuVariable *variable)
{
  variable->unit = typeElement.attribute("unit");
  variable->displayUnit = typeElement.attribute("displayUnit");
  variable->min = typeElement.attribute("min");
  variable->max = typeElement.attribute("max");
  variable->nominal = typeElement.attribute("nominal");
}

QMap<QString, FmuTypeDefinition> readDeclaredTypes(const QDomElement &root)
{
  QMap<QString, FmuTypeDefinition> declaredTypes;
  const QDomElement typeDefinitions = firstChildElementByName(root, "TypeDefinitions");
  for (QDomElement simpleType = firstChildElementByName(typeDefinitions, "SimpleType"); !simpleType.isNull();
       simpleType = simpleType.nextSiblingElement(simpleType.tagName())) {
    const QString name = simpleType.attribute("name");
    if (name.isEmpty()) {
      continue;
    }
    const QDomElement typeElement = firstChildElementByNames(simpleType,
        QSet<QString>() << "Real" << "Integer" << "Boolean" << "String" << "Enumeration");
    if (!typeElement.isNull()) {
      FmuTypeDefinition typeDefinition;
      typeDefinition.type = elementName(typeElement);
      typeDefinition.unit = typeElement.attribute("unit");
      typeDefinition.displayUnit = typeElement.attribute("displayUnit");
      typeDefinition.min = typeElement.attribute("min");
      typeDefinition.max = typeElement.attribute("max");
      typeDefinition.nominal = typeElement.attribute("nominal");
      declaredTypes.insert(name, typeDefinition);
    }
  }
  return declaredTypes;
}

bool inflateRaw(const QByteArray &compressed, int uncompressedSize, QByteArray *uncompressed, QString *errorString)
{
  uncompressed->resize(uncompressedSize);
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(compressed.constData()));
  stream.avail_in = compressed.size();
  stream.next_out = reinterpret_cast<Bytef*>(uncompressed->data());
  stream.avail_out = uncompressed->size();
  int result = inflateInit2(&stream, -MAX_WBITS);
  if (result != Z_OK) {
    if (errorString) {
      *errorString = "Failed to initialize zlib for FMU extraction.";
    }
    return false;
  }
  result = inflate(&stream, Z_FINISH);
  inflateEnd(&stream);
  if (result != Z_STREAM_END) {
    if (errorString) {
      *errorString = "Failed to inflate modelDescription.xml from FMU.";
    }
    return false;
  }
  uncompressed->resize(stream.total_out);
  return true;
}

bool extractModelDescriptionXml(const QString &fmuFileName, QByteArray *xml, QString *errorString)
{
  QFile file(fmuFileName);
  if (!file.open(QIODevice::ReadOnly)) {
    if (errorString) {
      *errorString = QString("Unable to open FMU %1.").arg(fmuFileName);
    }
    return false;
  }

  const QByteArray data = file.readAll();
  const QByteArray endSignature("\x50\x4b\x05\x06", 4);
  const int eocdOffset = data.lastIndexOf(endSignature);
  if (eocdOffset < 0 || eocdOffset + 22 > data.size()) {
    if (errorString) {
      *errorString = "Invalid FMU zip: end of central directory not found.";
    }
    return false;
  }

  const quint16 entries = readUInt16(data, eocdOffset + 10);
  const quint32 centralDirectoryOffset = readUInt32(data, eocdOffset + 16);
  int offset = centralDirectoryOffset;
  for (int i = 0; i < entries && offset + 46 <= data.size(); ++i) {
    if (readUInt32(data, offset) != 0x02014b50) {
      break;
    }
    const quint16 method = readUInt16(data, offset + 10);
    const quint32 compressedSize = readUInt32(data, offset + 20);
    const quint32 uncompressedSize = readUInt32(data, offset + 24);
    const quint16 fileNameLength = readUInt16(data, offset + 28);
    const quint16 extraLength = readUInt16(data, offset + 30);
    const quint16 commentLength = readUInt16(data, offset + 32);
    const quint32 localHeaderOffset = readUInt32(data, offset + 42);
    const QString entryName = QString::fromUtf8(data.mid(offset + 46, fileNameLength));

    if (entryName == "modelDescription.xml") {
      if (localHeaderOffset + 30 > static_cast<quint32>(data.size()) || readUInt32(data, localHeaderOffset) != 0x04034b50) {
        break;
      }
      const quint16 localFileNameLength = readUInt16(data, localHeaderOffset + 26);
      const quint16 localExtraLength = readUInt16(data, localHeaderOffset + 28);
      const quint32 payloadOffset = localHeaderOffset + 30 + localFileNameLength + localExtraLength;
      if (payloadOffset + compressedSize > static_cast<quint32>(data.size())) {
        break;
      }
      const QByteArray compressed = data.mid(payloadOffset, compressedSize);
      if (method == 0) {
        *xml = compressed;
        return true;
      } else if (method == 8) {
        return inflateRaw(compressed, uncompressedSize, xml, errorString);
      } else {
        if (errorString) {
          *errorString = QString("Unsupported FMU zip compression method %1.").arg(method);
        }
        return false;
      }
    }
    offset += 46 + fileNameLength + extraLength + commentLength;
  }

  if (errorString) {
    *errorString = "modelDescription.xml not found in FMU.";
  }
  return false;
}

QString childTypeName(const QDomElement &scalarVariable)
{
  for (QDomNode child = scalarVariable.firstChild(); !child.isNull(); child = child.nextSibling()) {
    const QDomElement childElement = child.toElement();
    if (!childElement.isNull()) {
      return elementName(childElement);
    }
  }
  return "Real";
}

bool parseModelDescription(const QByteArray &xml, QString *defaultModelName, QList<FmuVariable> *variables, QString *errorString)
{
  QDomDocument document;
  QString parseError;
  int line = 0;
  int column = 0;
  if (!document.setContent(xml, &parseError, &line, &column)) {
    if (errorString) {
      *errorString = QString("Failed to parse modelDescription.xml at %1:%2: %3").arg(line).arg(column).arg(parseError);
    }
    return false;
  }

  const QDomElement root = document.documentElement();
  if (root.isNull() || elementName(root) != "fmiModelDescription") {
    setError(errorString, "Invalid modelDescription.xml: root element is not fmiModelDescription.");
    return false;
  }
  const QString fmiVersion = root.attribute("fmiVersion");
  if (!isFmi2Version(fmiVersion)) {
    setError(errorString, QString("FMU is not an FMI 2.0 Co-Simulation FMU (fmiVersion=\"%1\").").arg(fmiVersion));
    return false;
  }
  if (isFmi2Version(fmiVersion)) {
    if (root.attribute("modelName").isEmpty()) {
      setError(errorString, "Invalid FMI 2.0 modelDescription.xml: missing fmiModelDescription.modelName.");
      return false;
    }
    if (root.attribute("guid").isEmpty()) {
      setError(errorString, "Invalid FMI 2.0 modelDescription.xml: missing fmiModelDescription.guid.");
      return false;
    }
    const QDomElement coSimulation = firstChildElementByName(root, "CoSimulation");
    if (coSimulation.isNull()) {
      setError(errorString, "FMU is not an FMI 2.0 Co-Simulation FMU: missing CoSimulation element.");
      return false;
    }
    if (coSimulation.attribute("modelIdentifier").isEmpty()) {
      setError(errorString, "Invalid FMI 2.0 Co-Simulation FMU: missing CoSimulation.modelIdentifier.");
      return false;
    }
    if (firstChildElementByName(root, "ModelVariables").isNull()) {
      setError(errorString, "Invalid FMI 2.0 modelDescription.xml: missing mandatory ModelVariables element.");
      return false;
    }
    if (firstChildElementByName(root, "ModelStructure").isNull()) {
      setError(errorString, "Invalid FMI 2.0 modelDescription.xml: missing mandatory ModelStructure element.");
      return false;
    }
  }
  if (!isCoSimulationModelDescription(root, fmiVersion)) {
    setError(errorString, QString("FMU is not a supported Co-Simulation FMU for COSIM import (fmiVersion=\"%1\").").arg(fmiVersion));
    return false;
  }

  *defaultModelName = root.attribute("modelName", "CoSimulationFMU");
  const QDomElement modelVariables = firstChildElementByName(root, "ModelVariables");
  if (modelVariables.isNull()) {
    return true;
  }

  const QMap<QString, FmuTypeDefinition> declaredTypes = readDeclaredTypes(root);
  if (fmiVersion.startsWith("3.")) {
    for (QDomNode node = modelVariables.firstChild(); !node.isNull(); node = node.nextSibling()) {
      const QDomElement variableElement = node.toElement();
      if (variableElement.isNull()) {
        continue;
      }
      FmuVariable variable;
      variable.name = variableElement.attribute("name");
      variable.causality = variableElement.attribute("causality");
      variable.variability = variableElement.attribute("variability");
      variable.initial = variableElement.attribute("initial");
      variable.valueReference = variableElement.attribute("valueReference");
      variable.description = variableElement.attribute("description");
      variable.type = elementName(variableElement);
      variable.start = variableElement.attribute("start");
      variable.hasDimensions = hasChildElement(variableElement, "Dimension");
      if (!variable.name.isEmpty()) {
        variables->append(variable);
      }
    }
  } else {
    for (QDomNode node = modelVariables.firstChild(); !node.isNull(); node = node.nextSibling()) {
      const QDomElement scalar = node.toElement();
      if (scalar.isNull() || elementName(scalar) != "ScalarVariable") {
        continue;
      }
      FmuVariable variable;
      variable.name = scalar.attribute("name");
      variable.causality = scalar.attribute("causality", isFmi2Version(fmiVersion) ? "local" : "");
      variable.variability = scalar.attribute("variability", isFmi2Version(fmiVersion) ? "continuous" : "");
      variable.initial = scalar.attribute("initial");
      variable.valueReference = scalar.attribute("valueReference");
      variable.description = scalar.attribute("description");
      variable.type = childTypeName(scalar);
      const QDomElement typeElement = firstChildElementByName(scalar, variable.type);
      variable.declaredType = typeElement.attribute("declaredType");
      readTypeAttributes(typeElement, &variable);
      if (!variable.declaredType.isEmpty() && declaredTypes.contains(variable.declaredType)) {
        const FmuTypeDefinition typeDefinition = declaredTypes.value(variable.declaredType);
        variable.type = typeDefinition.type;
        mergeTypeAttributes(&variable, typeDefinition);
      }
      variable.start = typeElement.attribute("start");
      if (!variable.name.isEmpty()) {
        variables->append(variable);
      }
    }
  }
  return true;
}

QString placementAnnotation(bool input, int index, int count)
{
  const int span = qMax(1, count - 1);
  const int y = count == 1 ? 0 : 80 - (160 * index / span);
  if (input) {
    return QString(" annotation(Placement(transformation(extent={{-120,%1},{-100,%2}})))").arg(y - 10).arg(y + 10);
  }
  return QString(" annotation(Placement(transformation(extent={{100,%1},{120,%2}})))").arg(y - 10).arg(y + 10);
}

QString cosimVariableAnnotation(const QString &fmiName)
{
  return QString(" annotation(__OpenModelica_CoSimVariable(name=%1))").arg(quoteModelicaString(fmiName));
}

QString cosimConnectorAnnotation(const QString &fmiName, bool input, int index, int count)
{
  QString placement = placementAnnotation(input, index, count).trimmed();
  placement.remove(QRegularExpression("^annotation\\("));
  placement.chop(1);
  return QString(" annotation(__OpenModelica_CoSimVariable(name=%1), %2)").arg(quoteModelicaString(fmiName), placement);
}

QString parameterStartValue(const FmuVariable &variable)
{
  if (variable.start.isEmpty()) {
    return QString();
  }
  if (variable.type == "Boolean") {
    const QString value = variable.start.trimmed().toLower();
    if (value == "1" || value == "true") {
      return "true";
    } else if (value == "0" || value == "false") {
      return "false";
    }
  }
  if (modelicaTypeFor(variable.type) == "String") {
    return quoteModelicaString(variable.start);
  }
  return variable.start;
}

QString realAttributeModifier(const FmuVariable &variable)
{
  QStringList attributes;
  if (!variable.unit.isEmpty()) {
    attributes.append(QString("unit=%1").arg(quoteModelicaString(variable.unit)));
  }
  if (!variable.displayUnit.isEmpty() && !variable.unit.isEmpty()) {
    attributes.append(QString("displayUnit=%1").arg(quoteModelicaString(variable.displayUnit)));
  }
  if (!variable.min.isEmpty()) {
    attributes.append(QString("min=%1").arg(variable.min));
  }
  if (!variable.max.isEmpty()) {
    attributes.append(QString("max=%1").arg(variable.max));
  }
  if (!variable.nominal.isEmpty()) {
    attributes.append(QString("nominal=%1").arg(variable.nominal));
  }
  return attributes.isEmpty() ? QString() : QString("(%1)").arg(attributes.join(", "));
}

void writeParameterDeclaration(QTextStream &stream, const FmuVariable &variable, const QString &name)
{
  const QString type = modelicaTypeFor(variable.type);
  stream << "  parameter " << type << " " << name;
  if (type == "Real") {
    stream << realAttributeModifier(variable);
  }
  const QString startValue = parameterStartValue(variable);
  if (!startValue.isEmpty()) {
    stream << " = " << startValue;
  }
  if (!variable.description.isEmpty()) {
    stream << " " << quoteModelicaString(variable.description);
  }
  stream << cosimVariableAnnotation(variable.name) << ";\n";
}

bool isParameterVariable(const FmuVariable &variable)
{
  if (variable.causality == "calculatedParameter") {
    return false;
  }
  return variable.causality == "parameter" || variable.causality == "structuralParameter"
         || variable.variability == "parameter";
}

bool isDisplayableScalarVariable(const FmuVariable &variable)
{
  return isSupportedScalarType(variable.type) && !variable.hasDimensions;
}

bool writeWrapper(const QString &fileName, const QString &className, const QString &fmuPath, const QList<FmuVariable> &variables,
                  bool generateInputConnectors, bool generateOutputConnectors, QString *errorString)
{
  QFile file(fileName);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
    if (errorString) {
      *errorString = QString("Unable to write wrapper %1.").arg(fileName);
    }
    return false;
  }

  QList<FmuVariable> inputs;
  QList<FmuVariable> outputs;
  QList<FmuVariable> parameters;
  for (const FmuVariable &variable : variables) {
    if (!isDisplayableScalarVariable(variable)) {
      continue;
    }
    if (variable.causality == "input" && !isParameterVariable(variable)) {
      inputs.append(variable);
    } else if (variable.causality == "output") {
      outputs.append(variable);
    } else if (isParameterVariable(variable)) {
      parameters.append(variable);
    }
  }

  QSet<QString> usedNames;
  QTextStream stream(&file);
  stream.setCodec("UTF-8");
  stream << "within;\n";
  stream << "model " << className << "\n";

  if (generateInputConnectors) {
    for (int i = 0; i < inputs.size(); ++i) {
      const FmuVariable &variable = inputs.at(i);
      stream << "  " << connectorTypeFor(variable.type, true) << " " << uniqueIdentifier(variable.name, &usedNames)
             << cosimConnectorAnnotation(variable.name, true, i, inputs.size()) << ";\n";
    }
  }
  if (generateOutputConnectors) {
    for (int i = 0; i < outputs.size(); ++i) {
      const FmuVariable &variable = outputs.at(i);
      stream << "  " << connectorTypeFor(variable.type, false) << " " << uniqueIdentifier(variable.name, &usedNames)
             << cosimConnectorAnnotation(variable.name, false, i, outputs.size()) << ";\n";
    }
  }

  for (const FmuVariable &variable : parameters) {
    const QString name = uniqueIdentifier(variable.name, &usedNames);
    writeParameterDeclaration(stream, variable, name);
  }

  stream << "  annotation(__OpenModelica_CoSimFMU(file=" << quoteModelicaString(QFileInfo(fmuPath).absoluteFilePath())
         << ", kind=\"CoSimulation\"),\n";
  stream << "    Icon(graphics={\n";
  stream << "      Rectangle(extent={{-100,100},{100,-100}}, lineColor={0,0,0}, fillColor={240,240,240}, fillPattern=FillPattern.Solid),\n";
  stream << "      Text(extent={{-100,40},{100,0}}, lineColor={0,0,0}, textString=\"%name\"),\n";
  stream << "      Text(extent={{-100,-50},{100,-90}}, lineColor={0,0,0}, textString=\"Co-Simulation\")}),\n";
  stream << "    uses(Modelica(version=\"4.1.0\")));\n";
  stream << "end " << className << ";\n";
  return true;
}
}

bool CoSimFMUImport::importCoSimulationFMU(const QString &fmuFileName, const QString &outputDirectory, const QString &modelName,
                                          bool generateInputConnectors, bool generateOutputConnectors, QString *modelicaFileName,
                                          QString *errorString)
{
  QByteArray modelDescriptionXml;
  if (!extractModelDescriptionXml(fmuFileName, &modelDescriptionXml, errorString)) {
    return false;
  }

  QString defaultModelName;
  QList<FmuVariable> variables;
  if (!parseModelDescription(modelDescriptionXml, &defaultModelName, &variables, errorString)) {
    return false;
  }

  const QString classBaseName = modelName.isEmpty() ? defaultModelName : modelName;
  const QString className = sanitizeIdentifier(QString("%1_cs_FMU").arg(classBaseName), "CoSimulationFMU_cs_FMU");
  QString targetDirectory = outputDirectory;
  if (targetDirectory.isEmpty()) {
    targetDirectory = QFileInfo(fmuFileName).absolutePath();
  }
  QDir().mkpath(targetDirectory);

  const QString wrapperFileName = QDir(targetDirectory).absoluteFilePath(QString("%1.mo").arg(className));
  if (!writeWrapper(wrapperFileName, className, fmuFileName, variables, generateInputConnectors, generateOutputConnectors, errorString)) {
    return false;
  }

  if (modelicaFileName) {
    *modelicaFileName = wrapperFileName;
  }
  return true;
}
