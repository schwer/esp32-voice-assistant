Minimal stand-ins for the ESP-IDF and FreeRTOS headers, so a few firmware files that
only need a lock, a log line and the storage folder can be compiled and tested on
Linux as they are (appointments.c, conversations.c). Single-threaded: the "mutex"
does nothing. STORAGE_ROOT points at build/fs, which the tests create and clear.
