# 提交 f775ac7 修改清单

完整提交：

```text
f775ac782fc41115900415e23880b768988c0919
```

用途：在尚未包含该提交的代码上，按以下内容复现修改。

## 1. ModelSourcePathCache.cpp

文件：

```text
OMEdit/OMEditLIB/Modeling/ModelSourcePathCache.cpp
```

在 `ModelSourcePathCache::cacheFileName()` 中修改：

```diff
-  return QDir(modelFileInfo.absolutePath()).absoluteFilePath(QString("%1.ecos.json").arg(pLibraryTreeItem->getNameStructure()));
+  return QDir(modelFileInfo.absolutePath()).absoluteFilePath(QString("%1.cosim.json").arg(pLibraryTreeItem->getNameStructure()));
```

## 2. SimulationDialog.cpp

文件：

```text
OMEdit/OMEditLIB/Simulation/SimulationDialog.cpp
```

### 2.1 修改 source cache 函数名

```diff
-QString ecosSourceCacheFileName(const SimulationOptions &simulationOptions)
+QString cosimSourceCacheFileName(const SimulationOptions &simulationOptions)
```

### 2.2 修改 source cache 文件后缀

在上述函数中修改：

```diff
-  return QDir(modelFileInfo.absolutePath()).absoluteFilePath(QString("%1.ecos.json").arg(simulationOptions.getClassName()));
+  return QDir(modelFileInfo.absolutePath()).absoluteFilePath(QString("%1.cosim.json").arg(simulationOptions.getClassName()));
```

### 2.3 修改 Co-Simulation 提示

在 `SimulationDialog::setUpForm()` 中修改：

```diff
-  mpCoSimulationCheckBox->setToolTip(tr("Run the model with ECOS via the OMEdit co-simulation Python runner."));
+  mpCoSimulationCheckBox->setToolTip(tr("Run the model with COSIM via the OMEdit co-simulation Python runner."));
```

### 2.4 修改 source cache 函数调用

在 `SimulationDialog::createAndShowSimulationOutputWidget()` 中修改：

```diff
-    const QString sourceCacheFileName = ecosSourceCacheFileName(simulationOptions);
+    const QString sourceCacheFileName = cosimSourceCacheFileName(simulationOptions);
```

### 2.5 修改保存模型函数注释

```diff
- * Saves the current model before running ECOS so the Python runner sees the
+ * Saves the current model before running COSIM so the Python runner sees the
```

### 2.6 修改结果处理函数注释

```diff
- * Handles the ECOS CSV result after the co-simulation process has finished.
+ * Handles the COSIM CSV result after the co-simulation process has finished.
```


## 修改完成后的检查

确认旧命名已清除：

```bash
rg -n "ecosSourceCacheFileName|\\.ecos\\.json|running ECOS|found for ECOS" \
  OMEdit/OMEditLIB/Modeling/ModelSourcePathCache.cpp \
  OMEdit/OMEditLIB/Simulation/SimulationDialog.cpp \
  ecospy/omedit_cosim_runner.py
```

该命令应无输出。

确认新命名存在：

```bash
rg -n "cosimSourceCacheFileName|\\.cosim\\.json|running COSIM|found for COSIM" \
  OMEdit/OMEditLIB/Modeling/ModelSourcePathCache.cpp \
  OMEdit/OMEditLIB/Simulation/SimulationDialog.cpp \
  ecospy/omedit_cosim_runner.py
```

## 使用 Git 直接应用

如果目标分支包含该提交的父提交，并且相关文件没有冲突，可以直接执行：

```bash
git cherry-pick f775ac782fc41115900415e23880b768988c0919
```

仅应用代码改动但不创建提交：

```bash
git show --format= f775ac782fc41115900415e23880b768988c0919 | git apply -
```
