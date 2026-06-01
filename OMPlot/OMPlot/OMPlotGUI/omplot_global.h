// Create new file d:OMEditOMPlotOMPlotOMPlotGUIomplot_global.h
#ifndef OMPLOT_GLOBAL_H
#define OMPLOT_GLOBAL_H

#include <QtCore/qglobal.h>

#if defined(OMPLOTLIB_MAKEDLL)     // Building the library
#  define OMPLOT_EXPORT Q_DECL_EXPORT
#elif defined(OMPLOTLIB_DLL)        // Using the library
#  define OMPLOT_EXPORT Q_DECL_IMPORT
#else
#  define OMPLOT_EXPORT
#endif

#endif // OMPLOT_GLOBAL_H