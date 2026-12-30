/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef COPYLISTMODEL_H
#define COPYLISTMODEL_H

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include <functional>

// The rows of a list in the window. With a QVariantList as its model, a view creates all rows
// again whenever one of them changes. This model reports only the rows that were added, removed
// or changed, so the others stay, and with them the scroll position.
class COpyListModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    // fetch returns the current entries, each a QVariantMap; key names the value in them that
    // identifies a row.
    COpyListModel(const QString &key, std::function<QVariantList()> fetch, QObject *parent = nullptr);

    int count() const;
    const QVariantList &rows() const;
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    // The only role is "modelData", the entry, like for a QVariantList.
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Fetches the rows now.
    void update();
    // Fetches them when control returns to the event loop, once for any number of calls.
    void scheduleUpdate();
    // The same for changes that keep coming, such as the progress of copies: the longer an update
    // takes, the longer the next one waits, so that long lists do not keep the window busy.
    void schedulePacedUpdate();

Q_SIGNALS:
    void countChanged();
    // After every update, also when no row changed.
    void updated();

private:
    void setRows(const QVariantList &rows);
    void insert(qsizetype first, const QVariantList &rows, const QStringList &keys);
    void remove(qsizetype first, qsizetype end);

    QString m_key;
    std::function<QVariantList()> m_fetch;
    QVariantList m_rows;
    QStringList m_keys;
    QTimer m_updateTimer;
    QElapsedTimer m_sinceUpdate;
    qint64 m_pauseMs = 0;
};

#endif // COPYLISTMODEL_H
