#pragma once

extern bool gCheckUpdates;

void UpdaterInit(const char *version);
// looks once per boot
void UpdaterStart(bool inMenu);
void UpdaterCancel();
// waits for the thread
void UpdaterStop();

// nullptr = nothing new
const char *UpdaterNewVersion();
bool UpdaterInstalled();
void UpdaterInstall();
