#pragma once

// osreport + sd:/wiiu/pro2vwii.log
void Log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// what the driver wrote in wii mode, once per boot
void CopyVwiiLog();
