#pragma once

namespace skkbot2::framealign {
bool logsEnabled();
bool patchCubeSnapEnabled();
void setLogsEnabled(bool v);
void setPatchCubeSnapEnabled(bool v);
void refreshFromSettings();
void logEvent(char const* tag, char const* detail);
}
