#pragma once
#include "TextProjection.h"
#include "VerticalLayout.h"
#include "FixedPage.h"
#include "InlineTypesetter.h"
#include <QTextDocument>
#include <QImage>
#include <QUrl>
#include <map>
#include <memory>

namespace mread {
class BookTextDocument : public QTextDocument
{
public:
    // A long chapter retains the source and style runs here. Visible fragments
    // are laid out separately without changing any public chapter or CFI.
    std::map<int, std::unique_ptr<BookTextDocument>> fragments;
    TextProjection projection;
    std::unique_ptr<VerticalLayout> vertical;
    std::unique_ptr<MixedPageLayout> plate;
    InlineTypesetter *typesetter = nullptr;
    explicit BookTextDocument(const QHash<QString, QByteArray> *resources, QObject *parent = nullptr)
        : QTextDocument(parent)
        , m_resources(resources)
    {
    }

protected:
    QVariant loadResource(int type, const QUrl &name) override
    {
        if (name.scheme() == QStringLiteral("mread-inline")) return {};
        if (type == QTextDocument::ImageResource && name.scheme() == QStringLiteral("mread")) {
            QString key = name.path();
            if (key.startsWith(QLatin1Char('/')))
                key.remove(0, 1);
            if (key.isEmpty())
                key = name.host();
            const auto it = m_resources->constFind(key);
            if (it != m_resources->constEnd()) {
                QImage img;
                if (img.loadFromData(it.value()))
                    return img;
            }
        }
        // Never delegate arbitrary publication URLs to Qt's default loader.
        return {};
    }

private:
    const QHash<QString, QByteArray> *m_resources = nullptr;
};
} // namespace mread
