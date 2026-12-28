#pragma once
#include "BookData.h"

namespace mread {
BookData loadIsolatedBook(const QString &path,BookFormat format,const QString &password,
                          const QString &assets,bool allowFonts);
}
