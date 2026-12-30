/*
 * SPDX-FileCopyrightText:
 * 2026 Erik Sundén
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "copylistmodel.h"

#include <QSet>

#include <algorithm>
#include <utility>

namespace {

constexpr int kModelDataRole = Qt::UserRole;

// The pause before a paced update: ten times as long as the last update took, within these limits.
constexpr qint64 kMinimumPauseMs = 100;
constexpr qint64 kMaximumPauseMs = 3000;

} // namespace

COpyListModel::COpyListModel(const QString &key, std::function<QVariantList()> fetch, QObject *parent)
    : QAbstractListModel(parent)
    , m_key(key)
    , m_fetch(std::move(fetch))
{
    m_updateTimer.setSingleShot(true);
    connect(&m_updateTimer, &QTimer::timeout, this, &COpyListModel::update);
}

int COpyListModel::count() const
{
    return static_cast<int>(m_rows.size());
}

const QVariantList &COpyListModel::rows() const
{
    return m_rows;
}

int COpyListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : count();
}

QVariant COpyListModel::data(const QModelIndex &index, int role) const
{
    return role == kModelDataRole && checkIndex(index, CheckIndexOption::IndexIsValid) ? m_rows.at(index.row()) : QVariant();
}

QHash<int, QByteArray> COpyListModel::roleNames() const
{
    return { { kModelDataRole, "modelData" } };
}

void COpyListModel::update()
{
    m_updateTimer.stop();
    QElapsedTimer duration;
    duration.start();
    setRows(m_fetch());
    Q_EMIT updated();
    m_pauseMs = std::clamp(10 * duration.elapsed(), kMinimumPauseMs, kMaximumPauseMs);
    m_sinceUpdate.start();
}

void COpyListModel::scheduleUpdate()
{
    m_updateTimer.start(0);
}

void COpyListModel::schedulePacedUpdate()
{
    if (!m_updateTimer.isActive()) {
        const qint64 pauseLeft = m_sinceUpdate.isValid() ? m_pauseMs - m_sinceUpdate.elapsed() : 0;
        m_updateTimer.start(static_cast<int>(std::max<qint64>(0, pauseLeft)));
    }
}

void COpyListModel::setRows(const QVariantList &rows)
{
    const int countBefore = count();
    QStringList keys;
    keys.reserve(rows.size());
    for (const QVariant &row : rows) {
        keys << row.toMap().value(m_key).toString();
    }

    // Rows that are gone, from the end so that the positions before them stay valid.
    const QSet<QString> kept(keys.cbegin(), keys.cend());
    for (qsizetype end = m_keys.size(); end > 0; --end) {
        qsizetype first = end;
        while (first > 0 && !kept.contains(m_keys.at(first - 1))) {
            --first;
        }
        remove(first, end);
        end = first;
    }
    // New rows go in front of the next row that stays.
    for (qsizetype first = 0; first < keys.size(); ++first) {
        qsizetype end = first;
        while (end < keys.size() && (first == m_keys.size() || m_keys.at(first) != keys.at(end))) {
            ++end;
        }
        insert(first, rows.mid(first, end - first), keys.mid(first, end - first));
        first = end;
    }
    // Rows that moved up were added again there; what is left of them is at the end.
    remove(keys.size(), m_keys.size());

    for (int i = 0; i < count(); ++i) {
        if (m_rows.at(i) != rows.at(i)) {
            m_rows[i] = rows.at(i);
            Q_EMIT dataChanged(index(i), index(i));
        }
    }
    if (count() != countBefore) {
        Q_EMIT countChanged();
    }
}

void COpyListModel::insert(qsizetype first, const QVariantList &rows, const QStringList &keys)
{
    if (rows.isEmpty()) {
        return;
    }
    beginInsertRows(QModelIndex(), static_cast<int>(first), static_cast<int>(first + rows.size() - 1));
    m_rows = m_rows.mid(0, first) + rows + m_rows.mid(first);
    m_keys = m_keys.mid(0, first) + keys + m_keys.mid(first);
    endInsertRows();
}

void COpyListModel::remove(qsizetype first, qsizetype end)
{
    if (first == end) {
        return;
    }
    beginRemoveRows(QModelIndex(), static_cast<int>(first), static_cast<int>(end - 1));
    m_rows.remove(first, end - first);
    m_keys.remove(first, end - first);
    endRemoveRows();
}
