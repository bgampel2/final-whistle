# Final Whistle: Rebuild a Club

Text-based RPG in C for the STM32 Nucleo-L476RG. You play over UART2 (ST-Link USB) in a serial terminal.
You are the technical director of Redfield United: explore the club, solve puzzles, sign players and play 10 matches a season over five seasons.

Version: v1.0 (branch: main)

## Files
- `Core/Src/main.c`: the whole game, built on Dr. Chin's/Dr. Kihei's UART boilerplate
- `myUSART2app.ioc`, `Drivers/`, `startup/`, `STM32L476RGTx_FLASH.ld`: the STM32CubeIDE project (USART2, 115200 8N1)

## Run on the board
1. In STM32CubeIDE: File > Import > Existing Projects into Workspace, and select this folder.
2. Build and flash to the NUCLEO-L476RG.
3. Open PuTTY: Serial, the ST-Link COM port (Device Manager), 115200, 8N1.

No printf or scanf: the game uses a small text formatter and line reader on the board UART.
Saves are stored in the last 2 KB page of Flash with a checksum.

## Controls
- Menus: type a number, then Enter
- Map: W A S D to move (no Enter), I inventory, Q menu (saves)

## Features
- Main menu: new game, continue, club history, quit, demo shortcut (option 5)
- Character creation, Easy and Hard difficulty
- Five rooms: Club Office, Scouting Office (transfer market), Training Ground, Boardroom, Press Room
- Three puzzles: Budget Audit, Club Quiz, Tactics Board (read the scouting stats and counter the rival)
- ASCII art: title, trophy, armband, ball, dossier
- NPCs: Dani, Manny, Simon, Martinez, Joseph, Fabrizio
- 10 matches per season, season review, three endings, Flash saves
