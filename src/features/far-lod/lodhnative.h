#ifndef LODHNATIVE_H
#define LODHNATIVE_H

#include <QString>
#include <QStringList>

class NifModel;

bool nifCreateLodhScene( NifModel * nif, const QString & filePath, QString * errorOut = nullptr, QStringList * notesOut = nullptr );

#endif
