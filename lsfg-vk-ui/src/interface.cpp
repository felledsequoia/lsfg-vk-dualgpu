/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include <QObject>
#include <QStringListModel>
#include <QStringList>
#include <QString>

#include "interface.hpp"
#include "configuration.hpp"

#include "lsfg-vk-utils/config.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

using namespace lsfgvk::ui;

Interface::Interface() {
    this->m_manager = std::make_unique<ConfigurationManager>();
    const auto& config{this->m_manager->now()};

    this->m_dll = QString::fromStdString(utils::fixDllPath(config.dll.value_or("")));
    this->m_allowHalfPrecision = config.allowHalfPrecision;

    QStringList profileList; // NOLINT (IWYU)
    for (const auto& profile : config.profiles)
        profileList.append(QString::fromStdString(profile.name));
    this->m_profiles = new QStringListModel(profileList, this);

    if (!config.profiles.empty()) {
        const auto& profile{config.profiles.front()};
        this->m_profileIndex = 0;
        this->m_profileSelected = true;

        QStringList activeInList; // NOLINT (header?)
        for (const auto& entry : profile.activeIn)
            activeInList.append(QString::fromStdString(entry));
        this->m_activeIn = new QStringListModel(this);
        this->m_activeIn->setStringList(activeInList);
        this->m_activeInIndex = 0;

        this->m_multiplier = profile.multiplier;
        this->m_flowScale = profile.flowScale;
        this->m_performanceMode = profile.performanceMode;
        this->m_pacingMode = static_cast<int>(profile.pacingMode);
        this->m_overridePresentMode = profile.overridePresentMode;
        this->m_preserveSwapchainImageCount = profile.preserveSwapchainImageCount;
    } else {
        this->m_profileIndex = -1;
        this->m_profileSelected = false;
    }

    // Connect signals
    QObject::connect(this, &Interface::addProfile, this, [this](int row) {
        utils::Configuration now{this->m_manager->now()};
        auto& profile{now.profiles.emplace_back()};
        profile.name = this->m_profiles->data(this->m_profiles->index(row))
            .toString().trimmed().toStdString();
        this->m_manager->update(now);
    });
    QObject::connect(this, &Interface::removeProfile, this, [this](size_t index) {
        utils::Configuration now{this->m_manager->now()};
        now.profiles.erase(now.profiles.begin()
            + static_cast<std::ptrdiff_t>(index));
        this->m_manager->update(now);
    });
    QObject::connect(this, &Interface::switchProfile, this, [this]() {
        const auto& now{this->m_manager->now()};

        this->m_profileSelected = this->m_profileIndex >= 0;
        if (this->m_profileSelected) {
            const auto& profile{now.profiles.at(static_cast<size_t>(this->m_profileIndex))};
            QStringList activeInList; // NOLINT (IWYU)
            for (const auto& entry : profile.activeIn)
                activeInList.append(QString::fromStdString(entry));
            this->m_activeIn->setStringList(activeInList);
            this->m_activeInIndex = 0;

            this->m_multiplier = profile.multiplier;
            this->m_flowScale = profile.flowScale;
            this->m_performanceMode = profile.performanceMode;
            this->m_pacingMode = static_cast<int>(profile.pacingMode);
            this->m_overridePresentMode = profile.overridePresentMode;
            this->m_preserveSwapchainImageCount = profile.preserveSwapchainImageCount;
        }
        emit this->edit(); // NOLINT (IWYU)
        emit this->refresh(); // NOLINT (IWYU)
    });
    QObject::connect(this, &Interface::edit, this, [this]() {
        utils::Configuration now{this->m_manager->now()};
        now.dll = this->m_dll.trimmed().isEmpty()
            ? std::nullopt : std::optional<std::string>(this->m_dll.trimmed().toStdString());
        now.allowHalfPrecision = this->m_allowHalfPrecision;
        if (this->m_profileSelected && this->m_profileIndex >= 0
                && static_cast<size_t>(this->m_profileIndex) < now.profiles.size()) {
            auto& profile{now.profiles.at(static_cast<size_t>(this->m_profileIndex))};
            profile.name = this->m_profiles->data(this->m_profiles->index(this->m_profileIndex))
                .toString().trimmed().toStdString();
            const auto& activeInList{this->m_activeIn->stringList()};
            profile.activeIn.clear();
            for (const auto& entry : activeInList)
                profile.activeIn.push_back(entry.toStdString());
            profile.multiplier = this->m_multiplier;
            profile.flowScale = this->m_flowScale;
            profile.performanceMode = this->m_performanceMode;
            profile.pacingMode = static_cast<utils::PacingMode>(this->m_pacingMode);
            profile.overridePresentMode = this->m_overridePresentMode;
            profile.preserveSwapchainImageCount = this->m_preserveSwapchainImageCount;
        }

        this->m_manager->update(now);
    });
}
