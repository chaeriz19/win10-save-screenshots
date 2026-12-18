# win10-save-screenshots
This application is able to save screenshots automatically in Windows 10.

# use this to build saver.cpp:
"g++ saver.cpp -o saver.exe -municode -mwindows -O2 -static -lgdiplus -lshell32 -luser32 -ladvapi32 -lole32"

change "DEFAULT_SAVE_DIR" if you want a different folder.

//   saver.exe --install     add to Windows startup and start running
//   saver.exe --uninstall   remove from Windows startup
//   saver.exe               just run (no startup change)

// taskkill /IM saver.exe /F        use this to kill the process.
// use ./saver.exe --install to put it in startup