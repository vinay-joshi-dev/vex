#pragma once

#include "chronovault/desktop/controllers/VaultController.hpp"

#include <QMainWindow>

class QButtonGroup;
class QLabel;
class QProgressBar;
class QPushButton;
class QStackedWidget;

namespace chronovault::desktop {

class ExplorerPage;
class InspectorPage;
class IntegrityPage;
class OverviewPage;
class RestorePage;
class SettingsPage;
class SourcesPage;
class TimelinePage;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

    void openVaultPath(const QString& path);

private slots:
    void onOpenVaultDialog();
    void onNewVaultDialog();
    void onStatusUpdated(const chronovault::VaultStatusInfo& status);
    void onBusyChanged(bool busy, const QString& description);
    void onProgressUpdated(const QString& stage, const QString& detail, int percent);
    void onOperationFailed(const QString& title, const QString& detail);

private:
    void setupUi();
    void setupShortcuts();
    void switchPage(int index);

    VaultController* controller_{nullptr};
    QButtonGroup* nav_group_{nullptr};
    QStackedWidget* stack_{nullptr};

    QLabel* top_vault_path_{nullptr};
    QLabel* top_lock_badge_{nullptr};
    QProgressBar* progress_bar_{nullptr};
    QPushButton* btn_cancel_{nullptr};
    QLabel* status_label_{nullptr};

    OverviewPage* overview_page_{nullptr};
    SourcesPage* sources_page_{nullptr};
    ExplorerPage* explorer_page_{nullptr};
    TimelinePage* timeline_page_{nullptr};
    InspectorPage* inspector_page_{nullptr};
    IntegrityPage* integrity_page_{nullptr};
    RestorePage* restore_page_{nullptr};
    SettingsPage* settings_page_{nullptr};
};

}  // namespace chronovault::desktop
