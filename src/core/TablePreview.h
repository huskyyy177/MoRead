#pragma once
#include <QAbstractTableModel>
#include <QStringList>

namespace mread {
// A virtualized view over two existing TSV strings. Keep ragged rows sparse:
// one wide row must not allocate a full rectangular matrix for every row.
class TablePreview : public QAbstractTableModel {
    Q_OBJECT
    Q_PROPERTY(QString body READ body WRITE setBody NOTIFY inputChanged)
    Q_PROPERTY(QString compare READ compare WRITE setCompare NOTIFY inputChanged)
    Q_PROPERTY(int changedCells READ changedCells NOTIFY inputChanged)
public:
    explicit TablePreview(QObject *parent=nullptr) : QAbstractTableModel(parent) {}
    QString body() const { return primary; }
    QString compare() const { return reference; }
    int changedCells() const { return changes; }
    void setBody(const QString &s) { assign(primary,s); }
    void setCompare(const QString &s) { assign(reference,s); }
    int rowCount(const QModelIndex &p={}) const override { return p.isValid()?0:int(rows.size()); }
    int columnCount(const QModelIndex &p={}) const override { return p.isValid()?0:columns; }
    QHash<int,QByteArray> roleNames() const override
    {
        return {{Qt::DisplayRole,"display"},{Qt::UserRole,"differs"},{Qt::UserRole+1,"opposite"}};
    }
    QVariant data(const QModelIndex &index,int role) const override
    {
        if (!index.isValid() || index.row()>=rowCount() || index.column()>=columns) return {};
        const auto &line=rows.at(index.row());
        const auto value=line.value(index.column());
        if (role==Qt::DisplayRole) return value;
        if (role==Qt::UserRole || role==Qt::UserRole+1) {
            const auto peer=index.row()<other.size()?other.at(index.row()).value(index.column()):QString{};
            if (role==Qt::UserRole+1) return peer;
            return !reference.isEmpty() && value!=peer;
        }
        return {};
    }
signals:
    void inputChanged();
private:
    using Grid=QList<QStringList>;
    static Grid parse(const QString &body)
    {
        Grid result;
        if (body.isEmpty()) return result;
        for (const auto &line:QStringView(body).split(u'\n')) {
            QStringList cells;
            for (const auto &cell:line.split(u'\t')) cells.append(cell.trimmed().toString());
            result.append(cells);
        }
        return result;
    }
    void assign(QString &field,const QString &value)
    {
        if (field==value) return;
        beginResetModel();
        field=value;
        rows=parse(primary);
        other=parse(reference);
        columns=changes=0;
        for (int i=0;i<qMax(rows.size(),other.size());++i) {
            const auto a=rows.value(i), b=other.value(i);
            columns=qMax(columns,int(a.size()));
            if (reference.isEmpty()) continue;
            for (int j=0;j<qMax(a.size(),b.size());++j)
                if (a.value(j)!=b.value(j)) ++changes;
        }
        endResetModel();
        emit inputChanged();
    }
    QString primary,reference;
    Grid rows,other;
    int columns=0,changes=0;
};
} // namespace mread
