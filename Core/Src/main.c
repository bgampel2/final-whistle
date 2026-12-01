/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Final Whistle: Rebuild a Club (text RPG)
  ******************************************************************************
  * @attention
  *
  * This game presents the user with a math question. It is played over the serial interface.
  * The user can reset the game with the on-board reset button of the NUCLEO board.
  * Baud Rate = 115200
  *
  * Copyright (c) 2023 STMicroelectronics.
  * Copyright (c) 2023 Dr. Billy Kihei, for CPE 2200
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <string.h> // for strlen(), memcpy()
#include <stdint.h>
#include <stdlib.h> // rand(), srand(), atoi()
#include <ctype.h>  // toupper(), isspace()
#include <stdarg.h> // for fw_printf
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
UART_HandleTypeDef huart2;
DMA_HandleTypeDef hdma_usart2_rx;
DMA_HandleTypeDef hdma_usart2_tx;

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_DMA_Init(void);
/* USER CODE BEGIN PFP */
static void sendMsg(const char *msg);
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
/* Shared between the UART interrupt (writer) and main loop (reader).
 * Both are volatile because the interrupt changes them "behind the compiler's back". */
volatile uint8_t dataAvail = 0; // 1 = a new key press is waiting in rxChar
volatile uint8_t rxChar = 0;    // last key the player pressed (copied out of rx_buff by the callback)
uint8_t rx_buff[1];             // the HAL receives into this buffer (HAL expects uint8_t*)

/* Send a text string to the terminal.
 * Blocking: returns only after every character has been sent, so messages
 * can never overlap and the next line of code can safely send again.
 * strlen() counts the characters but NOT the '\0' terminator, so no stray
 * null byte is sent (sizeof() would include it). */
static void sendMsg(const char *msg)
{
  HAL_UART_Transmit(&huart2, (uint8_t *)msg, (uint16_t)strlen(msg), HAL_MAX_DELAY);
}

/* =====================================================================
 * Final Whistle: Rebuild a Club  (v1.0)
 * Everything below is the game. It uses only the boilerplate's UART
 * (sendMsg / HAL_UART_Transmit for output, rxChar / dataAvail for input).
 * No printf or scanf: fw_printf below is a tiny formatter that supports
 * %d %s %c and %% and sends text out through the UART.
 * ===================================================================== */

/* ---- output ---- */
static void fw_putchar(int c)
{
  uint8_t b[2];
  if(c == '\n'){ b[0] = '\r'; b[1] = '\n'; HAL_UART_Transmit(&huart2, b, 2, HAL_MAX_DELAY); }
  else         { b[0] = (uint8_t)c;         HAL_UART_Transmit(&huart2, b, 1, HAL_MAX_DELAY); }
}
static void fw_putstr(const char *s) { while(*s) fw_putchar(*s++); }
static int  fw_puts(const char *s)   { fw_putstr(s); fw_putchar('\n'); return 0; }
static int  fw_printf(const char *fmt, ...)
{
  va_list ap; va_start(ap, fmt);
  for(; *fmt; fmt++){
    if(*fmt != '%'){ fw_putchar(*fmt); continue; }
    fmt++;
    if(*fmt == 'd'){
      int v = va_arg(ap, int); char tmp[12]; int n = 0; unsigned u;
      if(v < 0){ fw_putchar('-'); u = (unsigned)(-(v + 1)) + 1u; } else u = (unsigned)v;
      do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while(u);
      while(n) fw_putchar(tmp[--n]);
    }else if(*fmt == 's'){ fw_putstr(va_arg(ap, const char *)); }
    else if(*fmt == 'c'){ fw_putchar(va_arg(ap, int)); }
    else if(*fmt == '%'){ fw_putchar('%'); }
    else if(*fmt == 0) break;
  }
  va_end(ap); return 0;
}
#define printf   fw_printf
#define puts     fw_puts
#define putchar  fw_putchar
#define fflush(x) ((void)0)

/* Wait for a key. If the UART receiver ever stops (error, glitch, USB serial hiccup),
 * restart it here so the game never goes deaf. */
static void rx_wait(void)
{
  while(!dataAvail){
    if(huart2.RxState == HAL_UART_STATE_READY){
      __HAL_UART_CLEAR_OREFLAG(&huart2);
      __HAL_UART_CLEAR_FEFLAG(&huart2);
      __HAL_UART_CLEAR_NEFLAG(&huart2);
      HAL_UART_Receive_IT(&huart2, rx_buff, 1);
    }
  }
}

/* ---- input: read one line, echo it, wait for Enter ---- */
static int plat_getline(char *buf, int n)
{
  int i = 0;
  for(;;){
    rx_wait();                 /* wait for the UART interrupt to deliver a key */
    uint8_t c = rxChar; dataAvail = 0;
    if(c == '\r' || c == '\n'){ fw_putchar('\n'); break; }
    if((c == 8 || c == 127) && i > 0){ i--; fw_putstr("\b \b"); continue; }
    if(c >= 32 && c < 127 && i < n - 1){ buf[i++] = (char)c; fw_putchar(c); }
  }
  buf[i] = 0;
  return 1;
}

/* ---- random seed: time since reset (varies with when the player types) ---- */
static unsigned plat_seed(void) { return HAL_GetTick() ^ (SysTick->VAL << 8); }

/* ---- saves: last 2 KB page of Flash (bank 2, page 255), two 512-byte slots ---- */
#define SAVE_ADDR 0x080FF800UL
#define SAVE_PAGE 255
#define SLOT_SIZE 512
static uint8_t flash_page[2 * SLOT_SIZE];

static int plat_save(int slot, const void *d, unsigned n)
{
  if(n > SLOT_SIZE) return 0;
  memcpy(flash_page, (const void *)SAVE_ADDR, sizeof flash_page);   /* keep the other slot */
  memcpy(flash_page + slot * SLOT_SIZE, d, n);
  HAL_FLASH_Unlock();
  __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS);
  FLASH_EraseInitTypeDef e;
  e.TypeErase = FLASH_TYPEERASE_PAGES; e.Banks = FLASH_BANK_2; e.Page = SAVE_PAGE; e.NbPages = 1;
  uint32_t err = 0;
  if(HAL_FLASHEx_Erase(&e, &err) != HAL_OK){ HAL_FLASH_Lock(); return 0; }
  for(unsigned i = 0; i < sizeof flash_page; i += 8){
    uint64_t w; memcpy(&w, flash_page + i, 8);
    if(HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD, SAVE_ADDR + i, w) != HAL_OK){ HAL_FLASH_Lock(); return 0; }
  }
  HAL_FLASH_Lock();
  __HAL_FLASH_DATA_CACHE_DISABLE(); __HAL_FLASH_DATA_CACHE_RESET(); __HAL_FLASH_DATA_CACHE_ENABLE();
  return 1;
}
static int plat_load(int slot, void *d, unsigned n)
{
  if(n > SLOT_SIZE) return 0;
  memcpy(d, (const void *)(SAVE_ADDR + slot * SLOT_SIZE), n);   /* game.c checks magic + checksum */
  return 1;
}


/* ---- single key press (no Enter) and delay ---- */
static int plat_getkey(void)
{
  for(;;){
    rx_wait();
    uint8_t c = rxChar; dataAvail = 0;
    if(c == '\n') continue;          /* ignore LF if the terminal sends CR+LF */
    return c;
  }
}
static void plat_delay(unsigned ms) { HAL_Delay(ms); }


#define FIX      10     /* fixtures per season */
#define MAPW     15
#define MAPH     6
#define NITEMS   14
#define SAVE_MAGIC 0x46574C32u
#define HIST_MAGIC 0x46574831u

typedef enum { S_BOOT, S_MENU, S_HISTORY, S_NEW, S_LOAD, S_EXPLORE, S_MATCH, S_SEASON,
               S_SAVE, S_OVER, S_WIN, S_MEH, S_FINAL, S_QUIT } State;
enum { I_LEDGER, I_DANI, I_DOSSIER, I_BOARD, I_ARMBAND, I_MANNY, I_DESK, I_SIMON,
       I_LEGEND, I_JOSEPH, I_TARGETS, I_FABRIZIO, I_ASKED, I_LEGACY };   /* item ids */

typedef struct {
    uint32_t magic;
    char name[16];
    int phil, diff;                      /* background 1-3, difficulty 1 easy / 2 hard */
    int budget, rep, morale, squad;
    int season, week, points, trophies, fixturesLeft;
    int lineupSet, hasDossier, hasArmband, matchesLeft;
    int rivalStyle, myPlan, styleBonus;   /* rock-paper-scissors tactics */
    int area, px, py;
    int seasonLen, signLeft, wageExtra, youth, focus;
    uint8_t done[NITEMS];
    uint32_t sum;
} Save;

typedef struct { uint32_t magic; int games, wins, bestTrophies, lastOutcome; uint32_t sum; } Hist;

static Save g;
static Hist hist;
static int quit_flag, outcome;           /* outcome: 0 sacked, 1 victory, 2 mediocre */

/* ------------------------------------------------------------ maps */
#define NAREAS 5
static const char *MAPS[NAREAS][MAPH] = {
  { "###1###2###3###",              /* 0 Club Office (hub) */
    "#.............#",
    "#..L......D...#",
    "#.............#",
    "#........N....#",
    "######4########" },
  { "###############",              /* 1 Scouting Office / Transfer Market */
    "#.............#",
    "#....M...X....#",
    "#.............#",
    "#<............#",
    "###############" },
  { "###############",              /* 2 Training Ground */
    "#,,,,,,,A,,,,,#",
    "#,,F,,S,,,,,G,#",
    "#,,,,,,,,,,,,,#",
    "#<,,,,,,,,,,T,#",
    "###############" },
  { "###############",              /* 3 Boardroom */
    "#=============#",
    "#=====J===K===#",
    "#=============#",
    "#<============#",
    "###############" },
  { "###############",              /* 4 Press Room */
    "#:::::::::::::#",
    "#::::::P::::::#",
    "#:::::::::::::#",
    "#<::::::::::::#",
    "###############" }
};
static const char *AREA_NAME[NAREAS] = { "CLUB OFFICE", "SCOUTING OFFICE", "TRAINING GROUND", "BOARDROOM", "PRESS ROOM" };
static const char *AREA_DESC[NAREAS] = {
    "Wood panels, old photos, a ledger gathering dust. Doors lead to other rooms.",
    "Maps, tapes and a transfer desk. Manny hums over a stack of player files.",
    "Fresh-cut grass, cones and a tactics board. The tunnel leads to the stadium.",
    "A long oak table. Joseph, the chairman, watches the clock.",
    "Cameras and microphones. Fabrizio from the press is waiting." };
static const char *AREA_LEGEND[NAREAS] = {
    "L ledger   N Dani   D dossier   # wall\n   Doors: 1 Scouting   2 Training   3 Boardroom   4 Press Room",
    "M Manny   X transfer desk   < back to office",
    "F tactics board   A armband   S Simon   G Martinez\n   < back to office   T tunnel to matchday",
    "J Joseph   K letter from the board   < back to office",
    "P Fabrizio (press)   < back to office" };
static const int RETX[NAREAS] = { 0, 3, 7, 11, 6 }, RETY[NAREAS] = { 0, 1, 1, 1, 4 };   /* where '<' puts you in the office */
static const char *OPP[10] = { "Northgate Rovers", "Harbor Athletic", "Kingsford Town", "Ashby City", "Marlow Wanderers",
                               "Eastvale United", "Drayton Albion", "Stonebridge FC", "Calder Rangers", "Titan FC" };
/* Tactics: every rival has a style, every lineup counters one style and is weak to another. */
static const char *STYLE_NAME[3] = { "Attacking", "Defensive", "Possession" };
static const char *PLAN_NAME[3]  = { "Wing Play (4-4-2)", "Low Block (5-4-1)", "High Press (4-3-3)" };
static const int   STYLE_FIT[3][3] = { { -4, 8, 0 }, { 8, 0, -4 }, { 0, -4, 8 } };   /* [rival style][my plan] */
static const char *RIVAL_HINT[3] = { "They throw everyone forward.", "They sit deep and wait for a mistake.",
                                     "They keep the ball and set the tempo." };
static const int CROSS[3] = { 28, 9, 14 }, ENTRY[3] = { 41, 12, 33 };
static const char *FOCUS_NAME[6] = { "none", "Fitness", "Attack", "Defense", "Set pieces", "Development" };

/* ------------------------------------------------------------ helpers */
static void cls(void) {
#ifdef NO_CLS
    puts("\n==============================================================");
#else
    printf("\x1b[2J\x1b[H");
#endif
}
static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static void clamp_all(void) {
    g.rep = clampi(g.rep, 0, 100); g.morale = clampi(g.morale, 0, 100);
    g.squad = clampi(g.squad, 0, 100);
}
static char ask(const char *msg) {
    char b[64]; printf("%s", msg); fflush(stdout);
    if (!plat_getline(b, sizeof b)) { quit_flag = 1; return 0; }
    for (char *p = b; *p; p++) if (!isspace((unsigned char)*p)) return (char)toupper((unsigned char)*p);
    return 0;
}
static int ask_num(const char *msg) {
    char b[64]; printf("%s", msg); fflush(stdout);
    if (!plat_getline(b, sizeof b)) { quit_flag = 1; return -9999; }
    return atoi(b);
}
static char getkey(void) {                      /* one key press, no Enter needed */
    int c = plat_getkey();
    if (c < 0) { quit_flag = 1; return 0; }
    return (char)toupper((unsigned char)c);
}
static void pause_(void) { printf("\n[press any key]"); getkey(); }
static uint32_t checksum(const void *d, unsigned n) {
    const uint8_t *p = d; uint32_t h = 2166136261u;
    while (n--) { h ^= *p++; h *= 16777619u; } return h;
}

/* ------------------------------------------------------------ ASCII art */
static void art_title(void) {
    puts(" _____ ___ _   _    _    _      __        ___   _ ___ ____ _____ _     _____");
    puts("|  ___|_ _| \\ | |  / \\  | |     \\ \\      / / | | |_ _/ ___|_   _| |   | ____|");
    puts("| |_   | ||  \\| | / _ \\ | |      \\ \\ /\\ / /| |_| || |\\___ \\ | | | |   |  _|");
    puts("|  _|  | || |\\  |/ ___ \\| |___    \\ V  V / |  _  || | ___) || | | |___| |___");
    puts("|_|   |___|_| \\_/_/   \\_\\_____|    \\_/\\_/  |_| |_|___|____/ |_| |_____|_____|");
    puts("          R E B U I L D   A   C L U B");
}
static void art_trophy(void) {
    puts("       ___________");
    puts("      '._==_==_=_.'");
    puts("      .-\\:      /-.");
    puts("     | (|:.     |) |");
    puts("      '-|:.     |-'");
    puts("        \\::.    /");
    puts("         '::. .'");
    puts("           ) (");
    puts("         _.' '._");
    puts("        '-------'");
}
static void art_armband(void) {
    puts("     ___________________");
    puts("    /                   \\");
    puts("   |   *  CAPTAIN  *     |");
    puts("    \\___________________/");
}
static void art_ball(void) {
    puts("        .-'''-.");
    puts("      .'  /\\   '.");
    puts("     /   /  \\    \\");
    puts("    |   <    >    |");
    puts("     \\   \\  /    /");
    puts("      '.  \\/   .'");
    puts("        '-...-'");
}
static void art_dossier(void) {
    puts("     ______");
    puts("    /      \\________");
    puts("   | DOSSIER        |");
    puts("   | -------------- |");
    puts("   | target: ???    |");
    puts("   |________________|");
}

/* ------------------------------------------------------------ save/load */
static void save_game(void) {
    g.magic = SAVE_MAGIC; g.sum = 0; g.sum = checksum(&g, sizeof g - sizeof g.sum);
    plat_save(0, &g, sizeof g);
}
static int load_game(void) {
    Save t;
    if (!plat_load(0, &t, sizeof t)) return 0;
    if (t.magic != SAVE_MAGIC) return 0;
    uint32_t s = t.sum; t.sum = 0;
    if (checksum(&t, sizeof t - sizeof t.sum) != s) return 0;
    t.sum = s; g = t; return 1;
}
static void save_hist(void) {
    hist.magic = HIST_MAGIC; hist.sum = 0; hist.sum = checksum(&hist, sizeof hist - sizeof hist.sum);
    plat_save(1, &hist, sizeof hist);
}
static void load_hist(void) {
    Hist t;
    if (plat_load(1, &t, sizeof t) && t.magic == HIST_MAGIC) {
        uint32_t s = t.sum; t.sum = 0;
        if (checksum(&t, sizeof t - sizeof t.sum) == s) { t.sum = s; hist = t; return; }
    }
    memset(&hist, 0, sizeof hist);
}

/* ------------------------------------------------------------ status */
static void status_line(void) {
    printf("%s | Season %d/5  Week %d/%d | Budget %dk  Rep %d  Morale %d  Squad %d | Trophies %d\n",
           g.name, g.season, g.week, g.seasonLen, g.budget, g.rep, g.morale, g.squad, g.trophies);
}
static void new_season_flags(void) {
    memset(g.done, 0, sizeof g.done);
    g.hasArmband = 0; g.matchesLeft = 0; g.lineupSet = 0;
    g.points = 0; g.fixturesLeft = g.seasonLen; g.week = 1; g.signLeft = 2; g.focus = 0;
    g.rivalStyle = rand() % 3; g.myPlan = 0; g.styleBonus = 0;
    g.area = 0; g.px = 3; g.py = 4;
}

/* ------------------------------------------------------------ puzzles */
static int tries(void) { return g.diff == 2 ? 1 : 3; }

static int puzzle_audit(void) {
    int inc = 100 + (rand() % 9) * 10, wag = 60 + (rand() % 5) * 5, bon = 10 + (rand() % 5) * 5;
    int ans = inc - wag + bon;
    cls(); puts("== BUDGET AUDIT (puzzle) ==\n");
    printf("The ledger shows: income %d, wages %d, sponsor bonus %d.\n", inc, wag, bon);
    printf("What is the net balance?  (%d %s)\n", tries(), tries() == 1 ? "try" : "tries");
    for (int t = tries(); t > 0; t--) {
        int a = ask_num("> ");
        if (a == ans) { puts("Correct! The books balance."); return 1; }
        if (t > 1) puts("Not quite. Try again.");
    }
    puts("The numbers do not add up. The board is unhappy."); return 0;
}
static int puzzle_quiz(void) {
    static const char *Q[6] = {
        "How many players does each side field, goalkeeper included?\n  1) 10   2) 11   3) 12",
        "How many league points does a win earn?\n  1) 1   2) 2   3) 3",
        "How long is a standard match, not counting stoppage time?\n  1) 80 min   2) 90 min   3) 100 min",
        "What do we call it when a player scores three goals in one match?\n  1) Hat-trick   2) Triple   3) Treble",
        "How many points does a draw earn?\n  1) 0   2) 1   3) 2",
        "Where can only the goalkeeper normally use their hands?\n  1) Center circle   2) Penalty area   3) Corner arc" };
    static const char ANS[6] = { '2', '3', '2', '1', '2', '2' };
    int order[6] = { 0, 1, 2, 3, 4, 5 };
    for (int i = 5; i > 0; i--) { int j = rand() % (i + 1); int t = order[i]; order[i] = order[j]; order[j] = t; }
    int right = 0, need = g.diff == 2 ? 3 : 2;
    cls(); puts("== CLUB QUIZ with Dani (puzzle) ==\n");
    printf("Answer %d of 3 correctly.\n\n", need);
    for (int i = 0; i < 3; i++) {
        int k = order[i];
        printf("Q%d. %s\n", i + 1, Q[k]);
        char c = ask("> "); if (quit_flag) return 0;
        if (c == ANS[k]) { puts("  Right!\n"); right++; } else puts("  Wrong.\n");
    }
    printf("Score: %d/3\n", right);
    return right >= need;
}
/* Tactics board: study the rival's scouting report, then pick a lineup that counters their style. */
static void board_scout(void) {
    static const char *FORM[3] = { "3-4-3", "5-4-1", "4-3-3" };
    static const int POSS[3]  = { 52, 36, 63 };
    static const int PASS[3]  = { 310, 280, 640 };
    static const int SHOTS[3] = { 18, 7, 13 };
    static const int TACK[3]  = { 8, 21, 11 };
    static const int LONGB[3] = { 5, 24, 6 };
    int r = g.rivalStyle; char c;
    cls(); puts("== TACTICS BOARD: SCOUTING REPORT (puzzle) ==\n");
    printf("Next opponent: %s\n\n", OPP[g.week - 1]);
    printf("  Formation        %s\n  Possession       %d%%\n  Passes per game  %d\n", FORM[r], POSS[r], PASS[r]);
    printf("  Shots per game   %d\n  Tackles per game %d\n  Long balls       %d\n\n", SHOTS[r], TACK[r], LONGB[r]);
    if (g.hasDossier) printf("From your dossier:\n  Crosses per game    %d\n  Final-third entries %d\n\n", CROSS[r], ENTRY[r]);
    else if (g.diff == 1) printf("Scout note: %s\n\n", RIVAL_HINT[r]);
    else puts("(No scout note on Hard. Read the numbers.)\n");
    puts("Pick a lineup to counter them:");
    puts("  1) Wing Play  (4-4-2)   stretch them wide");
    puts("  2) Low Block  (5-4-1)   absorb pressure, hit on the break");
    puts("  3) High Press (4-3-3)   win the ball high up the pitch");
    do { c = ask("> "); if (quit_flag) return; } while (c < '1' || c > '3');
    g.myPlan = c - '1'; g.styleBonus = STYLE_FIT[r][g.myPlan]; g.lineupSet = 1;
    printf("\nLineup set: %s\n", PLAN_NAME[g.myPlan]);
    if (g.styleBonus > 0) puts("Coach: \"That is exactly what I would have picked.\"");
    else if (g.styleBonus < 0) puts("Coach: \"Hmm... that could backfire against this side.\"");
    else puts("Coach: \"Solid. Not special, not risky.\"");
}

/* ------------------------------------------------------------ item interaction */
static int deal(int fee) {
    if (g.signLeft <= 0) { puts("No deals left this season."); return 0; }
    if (fee > g.budget) { puts("Not enough budget."); return 0; }
    g.budget -= fee; g.signLeft--; return 1;
}
static void delta(const char *n, int v) { printf("%s %s%d   ", n, v >= 0 ? "+" : "-", v >= 0 ? v : -v); }

/* Transfer desk: spend the budget on players, or sell one. */
static void transfer_desk(void) {
    int h = g.diff == 2;
    for (;;) {
        cls(); puts("== TRANSFER MARKET ==\n"); status_line();
        printf("\nDeals left this season: %d\n\n", g.signLeft);
        printf("  1) Free agent     %dk   Squad +3, wages +1k per match\n", 40 + h * 10);
        printf("  2) Wonderkid      %dk   Squad +3, +2 every new season, wages +2k%s\n", 70 + h * 20,
               g.hasDossier ? "" : "   [needs the dossier]");
        printf("  3) Star striker   %dk   Squad +10, wages +5k per match\n", 200 + h * 50);
        puts("  4) Sell a player  +60k  Squad -3");
        puts("  0) Leave\n");
        char c = ask("> "); if (quit_flag) return;
        if (c == '0') return;
        if (c == '1' && deal(40 + h * 10)) { g.squad += 3; g.wageExtra += 1; puts("Signed a free agent. Squad +3."); }
        else if (c == '2') {
            if (!g.hasDossier) puts("You need the scouting dossier to find a wonderkid.");
            else if (g.youth >= 3) puts("The youth academy is full.");
            else if (deal(70 + h * 20)) { g.squad += 3; g.wageExtra += 2; g.youth++; puts("Signed a wonderkid. Squad +3, and he grows every season."); }
        }
        else if (c == '3' && deal(200 + h * 50)) { g.squad += 10; g.wageExtra += 5; puts("STAR SIGNING! Squad +10. His wages are huge."); }
        else if (c == '4') {
            if (g.signLeft <= 0) puts("No deals left this season.");
            else { g.signLeft--; g.budget += 60; g.squad -= 3; puts("Player sold. Budget +60k, Squad -3."); }
        }
        else if (c != '1' && c != '2' && c != '3') { continue; }
        clamp_all(); pause_();
    }
}

static void boardroom(void) {
    char c;
    puts("== BOARDROOM ==\n");
    puts("Joseph, the chairman, folds his hands.\n");
    puts("  1) Ask for more budget       (needs Reputation 40+)");
    puts("  2) Pitch the Legacy Plan     (needs the armband or a trophy)");
    puts("  3) Accept the board's targets");
    do { c = ask("> "); if (quit_flag) return; } while (c < '1' || c > '3');
    puts("");
    if (c == '1') {
        if (g.done[I_ASKED]) puts("Joseph: \"You already got your money this season.\"");
        else if (g.rep >= 40) { g.done[I_ASKED] = 1; g.budget += 80; puts("Joseph nods. \"Do not waste it.\"  Budget +80k"); }
        else { g.done[I_ASKED] = 1; g.rep -= 2; puts("Joseph frowns. \"Earn our trust first.\"  Reputation -2"); }
    } else if (c == '2') {
        if (g.done[I_LEGACY]) puts("Joseph: \"We heard the Legacy Plan already.\"");
        else if (g.hasArmband || g.trophies > 0) { g.done[I_LEGACY] = 1; g.rep += 6; puts("Joseph is moved. \"A club with a past has a future.\"  Reputation +6"); }
        else { g.done[I_LEGACY] = 1; g.rep -= 2; puts("Joseph: \"Where is the proof?\"  Reputation -2"); }
    } else { g.morale += 2; puts("Joseph: \"Good. Results, not excuses.\"  Morale +2"); }
    g.done[I_JOSEPH] = 1;
}

/* Press room: Fabrizio asks a trap question. One answer is best, one is a disaster. */
typedef struct { const char *t; int rep, mor; } Opt;
static void press_room(void) {
    static const char *PQ[3] = {
        "\"Your striker was seen out late before the match. Comment?\"",
        "\"Rumour says you will sell your best player for cash. True?\"",
        "\"Some say Redfield is too small to ever win again. Reply?\"" };
    static const Opt PO[3][4] = {
        { { "He is a professional. We handle it inside the club.", 2, 2 }, { "He is dropped. No excuses.", 1, -3 },
          { "No comment.", 0, 0 }, { "Fans should mind their own business.", -4, -2 } },
        { { "Nothing is decided. The club's project comes first.", 2, 2 }, { "I never talk about rumours.", 1, 0 },
          { "Everyone has a price.", -3, -3 }, { "Yes, it is already done.", -4, -2 } },
        { { "We are building something. Judge us at season's end.", 2, 2 }, { "Size does not win matches.", 1, 1 },
          { "Ask me after we win something.", 0, -1 }, { "Those people know nothing.", -3, -2 } } };
    int q = rand() % 3, ord[4] = { 0, 1, 2, 3 };
    for (int i = 3; i > 0; i--) { int j = rand() % (i + 1); int t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
    char c;
    puts("== PRESS CONFERENCE ==\n");
    printf("Fabrizio: %s\n\n", PQ[q]);
    for (int i = 0; i < 4; i++) printf("  %c) %s\n", '1' + i, PO[q][ord[i]].t);
    do { c = ask("> "); if (quit_flag) return; } while (c < '1' || c > '4');
    Opt o = PO[q][ord[c - '1']];
    g.rep += o.rep; g.morale += o.mor;
    puts("");
    if (o.rep >= 2) puts("The room applauds. Fabrizio: \"Great answer.\"");
    else if (o.rep >= 0) puts("Fabrizio shrugs and types something.");
    else puts("Flashbulbs everywhere. Tomorrow's headline will not be kind.");
    delta("Reputation", o.rep); delta("Morale", o.mor); puts("");
    g.done[I_FABRIZIO] = 1;
}

static void interact(int id) {
    cls(); status_line(); puts("");
    switch (id) {
    case I_LEDGER:
        if (puzzle_audit()) { g.budget += 40; g.rep += 2; puts("Budget +40k, Reputation +2"); }
        else { g.budget -= 20; puts("Budget -20k"); }
        g.done[id] = 1; break;
    case I_DANI:
        if (puzzle_quiz()) { g.morale += 6; g.squad += 1; puts("Dani approves. Morale +6, Squad +1"); }
        else { g.morale -= 5; puts("Dani is disappointed. Morale -5"); }
        g.done[id] = 1; break;
    case I_DOSSIER:
        puts("You found a scouting DOSSIER.\n"); art_dossier();
        puts("\nA hidden gem is listed, plus extra stats on every rival. Squad +2");
        g.hasDossier = 1; g.squad += 2; g.done[id] = 1; break;
    case I_BOARD:
        if (g.lineupSet) printf("Lineup already set: %s\n", PLAN_NAME[g.myPlan]);
        else { board_scout(); g.done[id] = 1; }
        break;
    case I_ARMBAND:
        puts("You picked up the CAPTAIN'S ARMBAND.\n"); art_armband();
        puts("\nWorn for the next 5 matches: bonus on the pitch. Morale +5");
        g.hasArmband = 1; g.matchesLeft = 5; g.morale += 5; g.done[id] = 1; break;
    case I_MANNY: {
        static const char *L[3] = {
            "Free agents are cheap, but a wonderkid needs the dossier. Find it in the office.",
            "Sell only when you must. Squad strength decides matches.",
            "Star signings are great, but their wages eat the budget. Watch it." };
        printf("Manny, the scout: \"%s\"\n", L[(g.season + g.week) % 3]); break; }
    case I_DESK: transfer_desk(); clamp_all(); return;
    case I_SIMON: {
        if (g.done[id]) { printf("Simon, the coach: \"We already train %s this week.\"\n", FOCUS_NAME[g.focus]); break; }
        puts("Simon, the coach: \"What should we work on this week?\"\n");
        puts("  1) Fitness      no injury scares this match");
        puts("  2) Attack       +4 strength");
        puts("  3) Defense      rival -4 strength");
        puts("  4) Set pieces   +2 strength, rival -2");
        puts("  5) Development  Squad +1 after the match");
        char c; do { c = ask("> "); if (quit_flag) return; } while (c < '1' || c > '5');
        g.focus = c - '0'; g.done[id] = 1;
        printf("\nTraining focus: %s\n", FOCUS_NAME[g.focus]); break; }
    case I_LEGEND:
        if (g.done[id]) { puts("Martinez, the old captain, nods. \"I told you what I know.\""); break; }
        printf("Martinez, the old captain, studies the fixture list.\nNext up: %s.\n", OPP[g.week - 1]);
        if (g.diff == 1) printf("\"%s\"\n", RIVAL_HINT[g.rivalStyle]);
        else puts("\"Watch their shots and tackles. The numbers never lie.\"");
        g.done[id] = 1; break;
    case I_JOSEPH:
        if (g.done[id]) puts("Joseph: \"We have already spoken this season.\""); else boardroom();
        break;
    case I_TARGETS: {
        int m = 3 * g.seasonLen, top = 0, champ = 0;
        while (top * 100 / m < 35) top++;
        while (champ * 100 / m < 75) champ++;
        puts("A sealed letter from the board:\n");
        printf("  Target: %d+ points for a top-half finish.\n  Win the league with %d+ points.\n", top, champ);
        g.done[id] = 1; break; }
    case I_FABRIZIO:
        if (g.done[id]) puts("Fabrizio: \"No more questions today.\""); else press_room();
        break;
    }
    clamp_all(); pause_();
}
static void inventory(void) {
    cls(); puts("== INVENTORY / STATUS ==\n"); status_line(); puts("");
    printf("Lineup set: %s\n", g.lineupSet ? PLAN_NAME[g.myPlan] : "no");
    printf("Training:   %s\n", FOCUS_NAME[g.focus]);
    printf("Dossier:    %s\n", g.hasDossier ? "yes" : "no");
    printf("Wonderkids: %d   Deals left: %d   Extra wages: %dk\n", g.youth, g.signLeft, g.wageExtra);
    printf("Armband:    %s", g.hasArmband ? "worn" : "no");
    if (g.hasArmband) printf(" (%d matches left)", g.matchesLeft);
    puts("\n");
    if (g.hasArmband) art_armband();
    if (g.trophies) { puts(""); art_trophy(); }
    pause_();
}

/* ------------------------------------------------------------ map */
static char tile(int a, int x, int y) {
    char c = MAPS[a][y][x];
    if (c == 'L' && g.done[I_LEDGER])  return '.';
    if (c == 'D' && g.done[I_DOSSIER]) return '.';
    if (c == 'F' && g.done[I_BOARD])   return ',';
    if (c == 'A' && g.done[I_ARMBAND]) return ',';
    if (c == 'K' && g.done[I_TARGETS]) return '=';
    return c;
}
static void draw_map(void) {
    printf("[ %s ]\n%s\n\n", AREA_NAME[g.area], AREA_DESC[g.area]);
    for (int y = 0; y < MAPH; y++) {
        printf("   ");
        for (int x = 0; x < MAPW; x++) putchar((x == g.px && y == g.py) ? '@' : tile(g.area, x, y));
        putchar('\n');
    }
    printf("\n   @ you   %s\n", AREA_LEGEND[g.area]);
    puts("   Move: W A S D (no Enter needed)   I inventory   Q menu");
}

/* ------------------------------------------------------------ states */
static State st_boot(void) {
    srand(plat_seed()); load_hist(); return S_MENU;
}
static void demo_setup(void) {
    memset(&g, 0, sizeof g);
    strcpy(g.name, "Demo"); g.phil = 2; g.diff = 1;
    g.budget = 300; g.rep = 78; g.morale = 70; g.squad = 72;
    g.season = 5; g.trophies = 2; g.seasonLen = FIX; new_season_flags();
    g.seasonLen = 2; g.fixturesLeft = 2;            /* short final season so the demo fits in class */
#ifdef TEST_SACK
    g.rep = 3; g.squad = 0; g.morale = 0; g.diff = 2;
#endif
}
static State st_menu(void) {
    cls(); art_title(); puts("");
    puts("   1) New Game\n   2) Continue\n   3) Club History\n   4) Quit\n   5) Demo (jump to final season)\n");
    for (;;) {
        char c = ask("> "); if (quit_flag) return S_QUIT;
        srand(plat_seed() ^ (unsigned)rand());
        if (c == '1') return S_NEW;
        if (c == '2') return S_LOAD;
        if (c == '3') return S_HISTORY;
        if (c == '4') return S_QUIT;
        if (c == '5') { demo_setup(); return S_EXPLORE; }
        puts("Unknown command.");
    }
}
static State st_history(void) {
    cls(); puts("== CLUB HISTORY ==\n");
    printf("Games finished: %d\nVictories:      %d\nBest trophies:  %d\n", hist.games, hist.wins, hist.bestTrophies);
    if (hist.games) printf("Last result:    %s\n", hist.lastOutcome == 1 ? "Victory" :
                           hist.lastOutcome == 0 ? "Sacked" : "Mediocre");
    if (hist.wins) { puts(""); art_trophy(); }
    pause_(); return S_MENU;
}
static State st_new(void) {
    char c;
    memset(&g, 0, sizeof g);
    cls(); puts("== CHARACTER CREATION ==\n");
    printf("Your name, Technical Director: ");
    char nm[64]; if (!plat_getline(nm, sizeof nm)) { quit_flag = 1; return S_QUIT; }
    nm[15] = 0; strcpy(g.name, nm[0] ? nm : "Boss");
    puts("\nChoose your philosophy:");
    puts("  1) Youth Developer  (Morale +15)");
    puts("  2) Tactician        (Squad +8)");
    puts("  3) Financier        (Budget +100k)");
    do { c = ask("> "); if (quit_flag) return S_QUIT; } while (c < '1' || c > '3');
    g.phil = c - '0';
    puts("\nChoose difficulty:");
    puts("  1) Easy  (500k budget, 3 tries per puzzle, weaker rivals)");
    puts("  2) Hard  (250k budget, 1 try per puzzle, stronger rivals)");
    do { c = ask("> "); if (quit_flag) return S_QUIT; } while (c != '1' && c != '2');
    g.diff = c - '0';
    g.budget = g.diff == 1 ? 500 : 250; g.rep = 40; g.morale = 50; g.squad = 50;
    g.season = 1; g.trophies = 0; g.seasonLen = FIX;
    if (g.phil == 1) g.morale += 15; else if (g.phil == 2) g.squad += 8; else g.budget += 100;
    new_season_flags(); clamp_all();
    cls(); printf("Welcome to Redfield United, %s.\n\n", g.name); art_ball();
    printf("\n%s mode. Five seasons to restore the club's legacy.\n", g.diff == 1 ? "Easy" : "Hard");
    puts("Goal: reach Season 5 with Reputation >= 80 and 2+ trophies.");
    pause_(); return S_EXPLORE;
}
static State st_load(void) {
    if (!load_game()) {
        puts("\nNo valid save found. Starting a new game.");
        pause_(); return S_NEW;
    }
    puts("\nSave loaded."); pause_(); return S_EXPLORE;
}
static void random_event(void) {
    if (rand() % 100 >= 25) return;
    puts("\n!! A rival club bids for your best player !!");
    char c;
    do { c = ask("1) Sell   2) Refuse > "); if (quit_flag) return; } while (c != '1' && c != '2');
    if (c == '1') { g.budget += 60; g.squad -= 4; puts("Sold. Budget +60k, Squad -4"); }
    else { g.morale += 5; puts("Refused. Morale +5"); }
    clamp_all(); pause_();
}
static State st_explore(void) {
    random_event();
    for (;;) {
        cls(); status_line(); puts(""); draw_map();
        printf("\n> "); char c = getkey(); if (quit_flag) return S_QUIT;
        int nx = g.px, ny = g.py;
        if (c == 'W') ny--; else if (c == 'S') ny++; else if (c == 'A') nx--; else if (c == 'D') nx++;
        else if (c == 'I') { inventory(); continue; }
        else if (c == 'Q') { save_game(); return S_MENU; }
        else continue;
        if (nx < 0 || nx >= MAPW || ny < 0 || ny >= MAPH || MAPS[g.area][ny][nx] == '#') continue;
        char t = tile(g.area, nx, ny);
        if (t == '3' && g.budget < 0) {
            puts("\nJoseph will not see anyone while the club is in debt."); pause_(); continue;
        }
        g.px = nx; g.py = ny;
        if (t == 'L') interact(I_LEDGER);
        else if (t == 'N') { if (!g.done[I_DANI]) interact(I_DANI); }
        else if (t == 'D') interact(I_DOSSIER);
        else if (t == 'F') interact(I_BOARD);
        else if (t == 'A') interact(I_ARMBAND);
        else if (t == 'M') interact(I_MANNY);
        else if (t == 'X') interact(I_DESK);
        else if (t == 'S') interact(I_SIMON);
        else if (t == 'G') interact(I_LEGEND);
        else if (t == 'J') interact(I_JOSEPH);
        else if (t == 'K') interact(I_TARGETS);
        else if (t == 'P') interact(I_FABRIZIO);
        else if (t >= '1' && t <= '4') { g.area = t - '0'; g.px = 2; g.py = 4; }
        else if (t == '<') { g.px = RETX[g.area]; g.py = RETY[g.area]; g.area = 0; }
        else if (t == 'T') {
            if (!g.lineupSet) { puts("\nSet your lineup first (tactics board)."); pause_(); }
            else return S_MATCH;
        }
        if (quit_flag) return S_QUIT;
    }
}

static int half_goals(int s) { int n = 0; for (int i = 0; i < 3; i++) if (rand() % 100 < s / 2) n++; return n; }

typedef struct { int min, type; } Ev;        /* type: 1 our goal, 0 their goal, 2 near miss */

static void art_pitch(void) {
    puts(" +-----------------+-----------------+");
    puts(" |                 |                 |");
    puts(" |[]               O               []|");
    puts(" |                 |                 |");
    puts(" +-----------------+-----------------+");
}

/* Prints one half as a minute-by-minute feed. su/so are the running score. */
static void play_half(int start, int gu, int go, int *su, int *so) {
    Ev ev[10]; int n = 0;
    for (int i = 0; i < gu; i++) { ev[n].min = start + rand() % 45; ev[n++].type = 1; }
    for (int i = 0; i < go; i++) { ev[n].min = start + rand() % 45; ev[n++].type = 0; }
    int chances = rand() % 3;                       /* 0-2 near misses for atmosphere */
    for (int i = 0; i < chances; i++) { ev[n].min = start + rand() % 45; ev[n++].type = 2; }
    for (int i = 1; i < n; i++) {                   /* sort events by minute */
        Ev t = ev[i]; int j = i - 1;
        while (j >= 0 && ev[j].min > t.min) { ev[j + 1] = ev[j]; j--; }
        ev[j + 1] = t;
    }
    if (n == 0) puts("  (a quiet half)");
    for (int i = 0; i < n; i++) {
        plat_delay(500);
        printf("  ");
        if (ev[i].min < 10) putchar(' ');
        printf("%d'  ", ev[i].min);
        if (ev[i].type == 1)      { (*su)++; printf("GOAL! Redfield scores!     %d - %d\n", *su, *so); }
        else if (ev[i].type == 0) { (*so)++; printf("Goal for the rivals.        %d - %d\n", *su, *so); }
        else puts("What a chance... saved!");
    }
    plat_delay(500);
}

static State st_match(void) {
    int bonus = 0, oppBonus = 0, restPenalty = 0, playRisk = 0;
    char c;
    cls(); puts("== MATCHDAY: PRE-MATCH TALK ==\n");
    puts("  1) Inspire the team   (Morale +5)");
    puts("  2) Tactical briefing  (+4 strength)");
    puts("  3) Press high         (+6 strength, rival +3)");
    do { c = ask("> "); if (quit_flag) return S_QUIT; } while (c < '1' || c > '3');
    if (c == '1') g.morale += 5; else if (c == '2') bonus += 4; else { bonus += 6; oppBonus += 3; }
    clamp_all();
    if (g.focus == 2) bonus += 4; else if (g.focus == 3) oppBonus -= 4; else if (g.focus == 4) { bonus += 2; oppBonus -= 2; }
    if (g.focus != 1 && rand() % 100 < 20) {                    /* injury check (Fitness training skips it) */
        puts("\nRonaldo, your star, is carrying a knock.");
        puts("  1) Play him (risk of a longer injury)");
        puts("  2) Rest him (-6 strength this match)");
        do { c = ask("> "); if (quit_flag) return S_QUIT; } while (c != '1' && c != '2');
        if (c == '2') restPenalty = 6; else playRisk = 1;
    }
    int us = g.squad + g.morale / 4 + bonus - restPenalty + g.styleBonus + rand() % 15;
    if (g.hasArmband && g.matchesLeft > 0) us += 5;
    int opp = 52 + g.season * 8 + (g.diff == 2 ? 10 : 0) + oppBonus + rand() % 15;
    int su = 0, so = 0;

    cls(); printf("== MATCHDAY: Redfield United vs %s ==\n\n", OPP[g.week - 1]);
    art_pitch();
    printf("\n  Their style: %s   Your plan: %s\n", STYLE_NAME[g.rivalStyle], PLAN_NAME[g.myPlan]);
    if (g.styleBonus > 0) puts("  Your lineup suits them well! (+8 strength)");
    else if (g.styleBonus < 0) puts("  Your lineup is a poor fit... (-4 strength)");
    puts("\n  KICK OFF!\n");
    plat_delay(900);
    play_half(1, half_goals(us), half_goals(opp), &su, &so);
    puts("\n  -- HALFTIME --"); printf("  Redfield United %d - %d %s\n", su, so, OPP[g.week - 1]);
    if (su < so) {                                              /* halftime talk */
        puts("\n  You are losing. Team talk:");
        puts("  1) Go all out attack (+6)   2) Fresh legs (+3)   3) Keep the plan");
        do { c = ask("> "); if (quit_flag) return S_QUIT; } while (c < '1' || c > '3');
        if (c == '1') us += 6; else if (c == '2') us += 3;
    } else plat_delay(1200);
    puts("\n  -- SECOND HALF --\n");
    play_half(46, half_goals(us), half_goals(opp), &su, &so);
    int fu = su, fo = so;
    puts("\n  == FULL TIME =="); printf("  Redfield United %d - %d %s\n\n", fu, fo, OPP[g.week - 1]);
    int wages = 12 + g.season * 3 + (g.diff == 2 ? 5 : 0) + g.wageExtra;
    g.budget -= wages;
    if (fu > fo) { puts("WIN! +3 points, Rep +2, Morale +3, income +20k"); g.points += 3; g.rep += 2; g.morale += 3; g.budget += 20; }
    else if (fu == fo) { puts("DRAW. +1 point, income +8k"); g.points += 1; g.budget += 8; }
    else { printf("LOSS. Rep -%d, Morale -4\n", g.diff == 2 ? 3 : 2); g.rep -= g.diff == 2 ? 3 : 2; g.morale -= 4; }
    printf("Wages paid: -%dk\n", wages);
    if (playRisk && rand() % 100 < 30) { puts("Ronaldo's knock gets worse. Squad -4"); g.squad -= 4; }
    if (g.budget < 0) { puts("You are over budget! Rep -3"); g.rep -= 3; }
    if (g.hasArmband && g.matchesLeft > 0 && --g.matchesLeft == 0) { g.hasArmband = 0; puts("The captain's armband wears out."); g.done[I_ARMBAND] = 0; }
    if (g.focus == 5) { g.squad += 1; puts("Development training pays off. Squad +1"); }
    g.lineupSet = 0; g.focus = 0; g.done[I_BOARD] = 0; g.done[I_SIMON] = 0; g.done[I_LEGEND] = 0;
    g.fixturesLeft--;
    if (g.week % 2 == 0) { g.done[I_JOSEPH] = 0; g.done[I_FABRIZIO] = 0; }     /* board and press are back every 2 matches */
    clamp_all();
    pause_();
    if (g.fixturesLeft > 0) { g.rivalStyle = rand() % 3; g.styleBonus = 0; g.week++; g.area = 2; g.px = 12; g.py = 3; return S_EXPLORE; }
    return S_SEASON;
}

static State st_season(void) {
    int max = 3 * g.seasonLen; int pos;
    int r = g.points * 100 / max;
    if (r >= 75) pos = 1; else if (r >= 50) pos = 4; else if (r >= 35) pos = 9; else if (r >= 20) pos = 14; else pos = 19;
    cls(); printf("== SEASON %d COMPLETE ==\n\n", g.season);
    printf("Points: %d / %d    Final position: %d\n\n", g.points, max, pos);
    if (pos <= 9) { puts("Target met (top half). Reputation +5"); g.rep += 5; }
    else { puts("Target missed. Reputation -5"); g.rep -= 5; }
    clamp_all();
    if (g.rep <= 0 || pos >= 18) { pause_(); outcome = 0; return S_OVER; }      /* sacked */
    if (pos == 1) { g.trophies++; g.rep += 8; clamp_all(); puts("\nCHAMPIONS! Trophies +1, Reputation +8\n"); art_trophy(); }
    pause_();
    if (g.season < 5) return S_SAVE;
    if (g.rep >= 80 && g.trophies >= 2) { outcome = 1; return S_WIN; }
    outcome = 2; return S_MEH;
}
static State st_save(void) {
    g.season++; g.squad += 2 * g.youth - 6; g.morale = (g.morale + 50) / 2;      /* ageing squad, fans cool off */
    new_season_flags(); clamp_all(); save_game();
    cls(); printf("Season %d begins. Game saved.\n\nTransfers between seasons: new faces arrive, old faces leave.\nThe squad has to bed in again. Squad -6 overall (wonderkids grow, though).\nThe fans settle down too: Morale drifts back toward normal.\n", g.season); pause_();
    return S_EXPLORE;
}
static State st_over(void) {
    cls(); puts("\n   G A M E   O V E R\n\n   The board has sacked you. Redfield's long wait continues.\n");
    pause_(); return S_FINAL;
}
static State st_win(void) {
    cls(); puts("\n   *** V I C T O R Y ***\n"); art_trophy();
    printf("\n   %s restored Redfield United's legacy.\n   %d trophies, reputation %d. The fans sing all night.\n",
           g.name, g.trophies, g.rep);
    pause_(); return S_FINAL;
}
static State st_meh(void) {
    cls(); puts("\n   STILL MEDIOCRE\n\n   Five seasons gone. The legacy is not quite restored.");
    printf("   Trophies %d, reputation %d. Try a new approach.\n", g.trophies, g.rep);
    pause_(); return S_FINAL;
}
static State st_final(void) {
    cls(); puts("== FINAL SCREEN ==\n");
    printf("%s: Season %d, Trophies %d, Reputation %d\n", g.name, g.season, g.trophies, g.rep);
    hist.games++; if (outcome == 1) hist.wins++;
    if (g.trophies > hist.bestTrophies) hist.bestTrophies = g.trophies;
    hist.lastOutcome = outcome; save_hist();
    puts("\nThanks for playing Final Whistle."); return S_QUIT;
}

void game_run(void) {
    State s = S_BOOT;
    while (s != S_QUIT && !quit_flag) {
        switch (s) {
        case S_BOOT:    s = st_boot(); break;
        case S_MENU:    s = st_menu(); break;
        case S_HISTORY: s = st_history(); break;
        case S_NEW:     s = st_new(); break;
        case S_LOAD:    s = st_load(); break;
        case S_EXPLORE: s = st_explore(); break;
        case S_MATCH:   s = st_match(); break;
        case S_SEASON:  s = st_season(); break;
        case S_SAVE:    s = st_save(); break;
        case S_OVER:    s = st_over(); break;
        case S_WIN:     s = st_win(); break;
        case S_MEH:     s = st_meh(); break;
        case S_FINAL:   s = st_final(); break;
        default:        s = S_QUIT; break;
        }
    }
    puts("\nGoodbye.");
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_USART2_UART_Init();
  MX_DMA_Init();
  /* USER CODE BEGIN 2 */
  // Arm the UART to receive ONE byte in the background. This is the only call
  // needed before the loop: after each byte arrives, HAL_UART_RxCpltCallback()
  // re-arms reception for the next byte.
  HAL_UART_Receive_IT(&huart2, rx_buff, 1);
  /* USER CODE END 2 */

  /* Run the game. The engine is a state machine inside game_run(). */
  game_run();

  // Game over
  sendMsg("See you later! Press the reset button to restart.\r\n");
  while(1);
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }
  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 1;
  RCC_OscInitStruct.PLL.PLLN = 10;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV7;
  RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
  RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }
  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief USART2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART2_UART_Init(void)
{

  /* USER CODE BEGIN USART2_Init 0 */

  /* USER CODE END USART2_Init 0 */

  /* USER CODE BEGIN USART2_Init 1 */

  /* USER CODE END USART2_Init 1 */
  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  huart2.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart2.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART2_Init 2 */

  /* USER CODE END USART2_Init 2 */

}

/**
  * Enable DMA controller clock
  */
static void MX_DMA_Init(void)
{

  /* DMA controller clock enable */
  __HAL_RCC_DMA1_CLK_ENABLE();

  /* DMA interrupt init */
  /* DMA1_Channel6_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Channel6_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel6_IRQn);
  /* DMA1_Channel7_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Channel7_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel7_IRQn);

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : B1_Pin */
  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : LD2_Pin */
  GPIO_InitStruct.Pin = LD2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LD2_GPIO_Port, &GPIO_InitStruct);

}

/* USER CODE BEGIN 4 */
/* If UART2 has received a byte from the user terminal this function
 * will be called.
 * dataAvail is used to indicate that the rx_buff has received new data and can be checked.
 */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  if(huart->Instance == USART2){
    rxChar = rx_buff[0]; // 1. Copy the byte out FIRST, before the next one can overwrite rx_buff
    dataAvail = 1;       // 2. Tell the main loop a new key is waiting
    HAL_UART_Receive_IT(&huart2, rx_buff, 1); // 3. Re-arm for the next key. Toggle a breakpoint on this line!
  }
}

/* If the UART reports an error (for example an overrun because a key arrived
 * while the CPU was halted at a breakpoint), the HAL stops receiving.
 * Re-arm here so the game keeps listening instead of going silent. */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if(huart->Instance == USART2){
    HAL_UART_Receive_IT(&huart2, rx_buff, 1);
  }
}
/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
