#pragma once

#include <QDomElement>
#include <QHash>
#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

namespace mread {

struct CssProps {
    enum Set : quint8 {
        SetBold = 1 << 0,
        SetItalic = 1 << 1,
        SetAlign = 1 << 2,
        SetHidden = 1 << 3,
    };
    quint8 set = 0;
    bool bold = false;
    bool italic = false;
    bool center = false;
    bool right = false;
    bool hidden = false;
    QMap<QString, QString> values;
    QSet<QString> important;

    void merge(const CssProps &other);
    void updateFlags();
    bool hasAlign() const { return set & SetAlign; }
};

// Offline cascade for the reflow and fixed-page converters. No script, URL
// fetching or external fonts are evaluated by this parser.
class CssLite
{
public:
    void parse(const QString &cssText);
    CssProps propsFor(const QString &tag, const QString &id, const QStringList &classes,
                      const QDomElement &element = {}) const;
    static QString safeStyleSheet(const QString &source);
    static QString reflowValue(const QString &property, const QString &value);
    static CssProps parseDeclarations(const QString &declarations);

private:
    struct Selector {
        QString tag;
        QString id;
        QStringList classes;
        struct Test {
            QString name, op, value;
            bool insensitive = false;
        };
        QList<Test> tests;
        struct Group {
            bool negate = false;
            QList<Selector> options;
        };
        QList<Group> groups;
        QChar combinator;
        bool parse(QStringView part, qint64 &weight, int depth = 0);
        bool matches(const QString &tagName, const QString &elementId, const QStringList &classNames,
                     const QDomElement &element) const;
    };
    struct Rule {
        QList<Selector> chain;
        CssProps props;
        qint64 specificity = 0;
        bool matchesAncestors(int at, const QDomElement &element, int &budget) const;
    };
    void parseRules(const QString &css, int depth);
    CssProps cascade(const QString &tag, const QString &id, const QStringList &classes,
                     const QDomElement &element, bool variablesOnly = false) const;
    QList<Rule> m_rules;
};

} // namespace mread
