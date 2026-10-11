/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#pragma once

#include <QObject>
#include <QStringListModel>
#include <QString>

#include "configuration.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace lsfgvk::ui {

    ///
    /// Interface for the user interface
    ///
    class Interface : public QObject {
        Q_OBJECT

#define RO_PROPERTY(type, name, signal) \
    Q_PROPERTY(type name \
        READ get_##name NOTIFY signal) \
public: \
    [[nodiscard]] type get_##name() const { \
        return this->m_##name; \
    } \
private:

#define RW_PROPERTY(type, name, signal) \
    Q_PROPERTY(type name \
        READ get_##name WRITE set_##name NOTIFY signal) \
public: \
    [[nodiscard]] type get_##name() const { \
        return this->m_##name; \
    } \
    void set_##name(type value) { \
        if (this->m_##name == value) \
            return; \
        this->m_##name = value; \
        emit signal(); \
    } \
private:

        RO_PROPERTY(QStringListModel*, profiles, refresh)
        RW_PROPERTY(int, profileIndex, switchProfile)

        RW_PROPERTY(QString, dll, edit) // NOLINT (pass by value)
        RW_PROPERTY(bool, allowHalfPrecision, edit)
        RO_PROPERTY(bool, profileSelected, refresh)

        RO_PROPERTY(QStringListModel*, activeIn, refresh)
        RW_PROPERTY(int, activeInIndex, refresh)
        RW_PROPERTY(uint32_t, multiplier, edit)
        RW_PROPERTY(float, flowScale, edit)
        RW_PROPERTY(bool, performanceMode, edit)
        RW_PROPERTY(int, pacingMode, edit)
        RW_PROPERTY(bool, overridePresentMode, edit)
        RW_PROPERTY(bool, preserveSwapchainImageCount, edit)

#undef RO_PROPERTY
#undef RW_PROPERTY
    public:
        explicit Interface();

        /* Profiles */

        Q_INVOKABLE void createProfile(const QString& name) {
            const QString value{name.trimmed()};
            if (value.isEmpty())
                return;

            const int row{this->m_profiles->rowCount()};
            this->m_profiles->insertRow(this->m_profiles->rowCount());
            this->m_profiles->setData(this->m_profiles->index(row), value);
            emit addProfile(row);
            emit edit();
        }

        Q_INVOKABLE void renameProfile(const QString& name) {
            const QString value{name.trimmed()};
            if (value.isEmpty())
                return;

            const int row{this->m_profileIndex};
            this->m_profiles->setData(this->m_profiles->index(row), value);
            emit edit();
        }

        Q_INVOKABLE void deleteProfile() {
            const int row{this->m_profileIndex};
            this->m_profiles->removeRow(row);
            if (this->m_profiles->rowCount() == 0)
                this->m_profileIndex = -1;
            else if (row == this->m_profiles->rowCount())
                this->m_profileIndex--;
            if (row >= 0) emit removeProfile(static_cast<size_t>(row));
            emit switchProfile();
        }

        /* Active In list */

        Q_INVOKABLE void addActiveIn(const QString& name) {
            const QString value{name.trimmed()};
            if (value.isEmpty())
                return;

            const int row{this->m_activeIn->rowCount()};
            this->m_activeIn->insertRow(this->m_activeIn->rowCount());
            this->m_activeIn->setData(this->m_activeIn->index(row), value);
            emit edit();
        }

        Q_INVOKABLE void removeActiveIn() {
            const int row{this->m_activeInIndex};
            this->m_activeIn->removeRow(row);
            if (this->m_activeIn->rowCount() == 0)
                this->m_activeInIndex = -1;
            else if (row == this->m_activeIn->rowCount())
                this->m_activeInIndex--;
            emit edit();
        }

    signals:
        void addProfile(int row);
        void removeProfile(size_t index);
        void switchProfile();
        void edit();
        void refresh();

    private:
        std::unique_ptr<ConfigurationManager> m_manager;

        QString m_dll;
        bool m_allowHalfPrecision;
        QStringListModel* m_profiles;
        int m_profileIndex;
        bool m_profileSelected; // If m_profileIndex is valid

        QStringListModel* m_activeIn;
        int m_activeInIndex;
        uint32_t m_multiplier;
        float m_flowScale;
        bool m_performanceMode;
        int m_pacingMode;
        bool m_overridePresentMode;
        bool m_preserveSwapchainImageCount;
    };

}
