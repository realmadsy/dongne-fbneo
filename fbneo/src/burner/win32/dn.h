// dn: ëë¤ì¤ë½ì¤ netplay mode (dn:synctest / dn:p2p). See docs/superpowers/plans in the k-arcade repo.
#pragma once

#include <string>
#include <vector>

struct DnPeer { int player; std::string ip; int port; };

struct DnArgs {
	std::string mode, game, autoInput;
	std::wstring rompath, soundDump, soundLog, frameLog, dump, ips;	// soundLog: the WASAPI rate control, a line per write (tests, docs/latency.md)	// ips: a patch .dat (FBNeo's IPS format); its .ips files sit beside it	// dump (dn:practice): both SF2 fighters' memory, 0x600 bytes a frame (tests)	// soundDump: raw 16-bit stereo, one block per emulated frame (tests). frameLog: see DnFrameLog
	int players = 2, me = 1, localPort = 7000, delay = 2, frames = 0;	// delay -1 = auto (--delay auto)
	int testStart = 0;		// --test-start <frame>: acts as if the start key went down at that frame, and reports the credits (tests)
	int testCrash = 0;		// --test-crash 1: crashes on the first input read (tests)
	int testHold = 0, testHoldMe = 0;	// --test-hold <frames> [--test-hold-me <player>]: a frame of advantage every that many frames, as GGPO's time sync asks (tests: the sound after a hold, owner 2026-11-30)
	int sndInterp = 3;		// FBNeo's nInterpolation in a match: 3 = the OKI's samples joined by straight lines (owner 2026-11-30, "지지직"); --snd-interp 1: as up to 0.2.113
	int testVolYm = -1, testVolOki = -1;	// --test-vol-ym / --test-vol-oki <percent> (tests): a CPS1 game's FM and ADPCM chips at that share of their usual volume
	bool sndBand = true;	// the frame's sound left as it is while the queue is near its target (aud_wasapi.cpp; owner 2026-12-01); --snd-band 0: fitted always
	bool sndStart = true;	// a frame more of sound queued for the match's first 10 s, then back over 5 s (aud_wasapi.cpp; owner 2026-11-30); --snd-start 0: not
	int sndTarget = 0;		// --snd-target <frames>: the sound queue kept that full (tests; 2 unless given)
	bool sndFill = true;	// the sound queue filled when the match starts and kept up (aud_wasapi.cpp bDnSndFill; owner 2026-11-30, "A"); --snd-fill 0: as up to 0.2.112
	int testSlow = 0;		// --test-slow <ms>: every 30th frame takes that much longer, like a slow PC re-running frames (tools/netsim.js --slow)
	std::wstring ramTrace, gfxDump, hpTrace;	// hpTrace (dn:synctest): both SF2 fighters' health every frame, one text line each	// tests: --ram-trace (dn:synctest) work RAM every 60th frame; --gfx-dump the tiles as drawn (after the stage edits)
	int boutEnd = 0;		// --bout-end n: the team relay - the game ends n frames after a bout is told (the win pose shows)
	int setFirst = 0;		// --set-first n (with --bout-end): a push-out set, first to n bouts: the game goes on between bouts
	int setWon[2] = { 0, 0 };	// --set-won a,b: the bouts each game side (1P, 2P) has won in the set so far
	bool feed = false;		// --feed 1: alone (playing while the room waits), still send out the inputs for spectators
	bool replay = false;	// --replay 1: a recorded match (implies --watch): all of the feed is there; paused, slower or faster, stepped and moved by {"cmd":"replay"}
	bool watch = false;		// --watch 1: a spectator: no session, the players' confirmed inputs come from the lobby ({"cmd":"feed"})
	bool fastStart = false;	// --fast-start 1: skip the boot, open on character select (DnFastStart)
	int vidSelect = -1, dwmSync = -1, audSelect = -1, audSegs = -1;	// --aud-select / --aud-segs (tests): 0 DirectSound, 2 WASAPI; frames of buffer	// --vid-select / --dwm-sync (tests): the blitter (0 DDraw, 2 DDrawFX, 3 DX9, 4 DX9 Alt, 5 D3D11) and FBNeo's "sync to DWM", over the settings file
	bool pollWait = true;	// the network looked at about every millisecond while the frame waits for its time (--poll-wait 0: not; owner 2026-11-24)
	bool pollLate = true;	// the network looked at again right after the pacing wait, before the frame's input (--poll-late 0: not; owner 2026-11-24)
	bool highPriority = true;	// the process at high priority, as Fightcade's emulator runs (--high-priority 0: normal; owner 2026-11-25)
	bool holdSmooth = true;	// --hold-smooth 0 turns it off: a frame of advantage is paid back over 8 frames 1/8 longer each, not one frame skipped (owner 2026-11-23)
	bool delayTrim = false;	// --delay-trim 1: the lobby's auto pick (from its probes) is lowered once if the game's own ping says less
	bool balance = true;	// hold a frame when 2+ frames ahead of the peer, not only from 3 (GGPO): rollbacks split evenly (owner 2026-11-22: on); --balance 0 turns it off
	bool fixDirs = false;	// --fix-dirs 1: a direction skipped between two diagonals is put in for a frame (DnFixDirs)
	bool latencyProbe = false;	// --latency-probe 1 (tests): the picture's top-left corner white in a frame whose input had Scroll Lock down (tools/latency)
	bool practice = false;	// --practice 1: alone, no session; SF2 Dash's other fighter follows the panel, KOF '98 opens its own practice mode
	std::string practiceSet;	// --practice-set: the settings to start with, as in the "practice" command
	std::string script;		// --script (dn:practice): frame,length,roles;... the player's presses, for tests
	std::wstring mission;	// --mission <file>: practice opens on a mission (a recording's lead-in run unseen, then attempts from its start; dn_netplay.cpp "missions")
	std::string tryScript;	// --try-script (dn:practice): frame,length,roles;... each attempt's presses, the frames counted from the attempt's start (tests)
	int demo = 0;			// --demo <speed>: a mission opens on its model, at speed tenths (2, 5, 10), as {"cmd":"mission","op":"demo"} does
	int recMark = -1;		// --rec-mark <frame> (dn:practice): a recording's mark at that frame, as {"cmd":"mission","op":"mark"} does (tests)
	std::wstring recSave;	// --rec-save <file> (dn:practice): the recording saved there at the end (tests)
	std::string practiceAt;	// --practice-at <frame>:<settings> (dn:practice): a practice command at that frame, e.g. 1340:"move":0 (tests)
	std::string missionAt;	// --mission-at <frame>:<body> (dn:practice): {"cmd":"mission",<body>} at that frame, as the lobby sends it (tests)
	std::vector<int> seats;	// --seats 2,1: the player number of each room player (room order) to start with; default 1, 2, ...
	bool runAhead = false;		// --runahead 1: show the frame after the real one (this player's screen only)
	int romTextFix = 2;	// --rom-text-fix N: a driver's fixes to a game's on-screen text up to level N only (a replay recorded before the later ones: its state checks still match); 1 the 3:3 ORDER SELECT, 2 its bosses' world names
	bool seatRestart = false;	// --seat-restart 1: a fighting game: seats never swap in play, an agreed swap is reported to restart with
	bool freeCoin = false;	// --free-coin 1: the coin key works and start is only start (tools/latency.ps1 times the coin key)
	unsigned int seed = 1;
	HWND parent = NULL;
	std::vector<DnPeer> peers;
};

// dn_cli.cpp
bool DnParseArgs(const wchar_t* cmdline, DnArgs& out, std::string& err);

// dn_ipc.cpp
void DnEmit(const char* json);
void DnEmitError(const char* code, const char* msg);
void DnEmitDrain(DWORD ms);			// wait (up to ms) until queued lines are written
void DnIpcStart(HWND parent);		// stdin reader thread + child-window mode when parent != NULL
HWND DnParentWnd();					// lobby window we live in, or NULL
bool DnChildRect(RECT* rc);			// placement inside the parent (physical px), false if not in child mode
HWND DnInputWnd();					// hidden top-level window: DirectInput needs one, and it receives raw keyboard input
const unsigned char* DnKeyState();	// child mode keyboard, DIK-indexed (0x80 = down), fed by raw input (see dn_ipc.cpp)
bool DnInputOn();					// the lobby has not paused input (key settings panel open)
bool DnHasInputFocus();				// child mode: the lobby window is in front (and not in its key settings)
bool DnIpcPoll();					// main thread: apply queued stdin commands; true = quit requested
bool DnStdinClosed();
std::vector<int> DnJsonInts(const std::string& line, const char* key);	// "key":[1,2] or "key":1 from our flat command lines

// intf/input/inp_interface.cpp
INT32 InputReadSwitch(const INT32 nCode);

// dn_netplay.cpp
bool DnTryMain(const wchar_t* cmdline, int& exitCode);	// true: fully handled (synctest, bad args); false: continue normal init
int DnRun(const DnArgs& a);
void DnSetSocd(const std::string& line);	// {"cmd":"socd","on":1}: left+right and up+down held together count as neither
void DnSetPadDevs(const std::string& line);	// {"cmd":"paddevs","d":[pad, guid x8, product x2, ...]}: before the keymap; saved pad numbers follow their devices
void DnSetKeymap(const std::string& line);	// {"cmd":"keymap","up":[200,16386],...,"fire1":[44]}: codes per role (keyboard DIK / FBNeo joystick)
bool DnRunAheadOn();					// run.cpp: lobby mode with --runahead 1 (and a game that allows it)
void DnRunAheadSave();					// run.cpp: the whole state, as rollback saves it
void DnRunAheadLoad();
void DnSetDelay(const std::string& line);	// {"cmd":"delay","frames":2}: the lobby sets the frame delay
void DnSnapAsk();	// {"cmd":"snap"}: a player's newest final state, for a late spectator
void DnWatchState(const std::string& line);	// {"cmd":"state","d":base64}: a spectator starts from it
void DnReplayCmd(const std::string& line);	// {"cmd":"replay","op":"pause"|"play"|"speed"|"step"|"seek","x":n}: a replay's controls
void DnWatchFeed(const std::string& line);	// {"cmd":"feed","from":f,"d":"n:w.w,...","h":"f:h,..."}: a spectator's next inputs (see dn_netplay.cpp)
void DnSetScanlines(const std::string& line);	// {"cmd":"scanlines","on":1}: Fightcade's scanlines over the picture (vid_directx9.cpp)
void DnSetVolume(const std::string& line);	// {"cmd":"volume","v":0-100}: the game's sound, from the lobby's slider
void DnSetSeat(const std::string& line);	// {"cmd":"seat","to":3}: move to that player number if nobody holds it
void DnSetPractice(const std::string& line);	// {"cmd":"practice","move":0,"guard":0,"stun":1}
void DnMissionCmd(const std::string& line);	// {"cmd":"mission","op":"demo"|"try"|"reset"|"mark"|"end"|"save",...}: a mission's controls, and recording one (dn_netplay.cpp "missions")
void DnSetHotkeys(const std::string& line);	// {"cmd":"hotkeys","hk":[code,mask,turbo,...]}: mask bit 0 = fire 1, turbo = period in frames or 0

// dn:p2p runs inside FBNeo's normal app + message loop (main.cpp / run.cpp hooks)
extern bool bDnNet;
int DnP2PLoad();			// instead of ProcessCmdLine(): 0 = go on to the message loop
int DnNetGetInput();		// RunFrame(): 0 = inputs applied, run the frame; 1 = skip this frame
void DnNetAdvanceFrame();	// RunFrame(): after the emulated frame
void DnFrameLog(char kind);	// RunFrame(): after painting
void DnNetIdle();			// RunIdle(): network poll, rollbacks, stats
int DnShutdown();			// end of WinMain: closes the session, returns the exit code

enum { DN_EXIT_OK = 0, DN_EXIT_DESYNC = 2, DN_EXIT_ROM = 3, DN_EXIT_PORT = 4, DN_EXIT_OTHER = 5, DN_EXIT_HANG = 6 };
extern volatile LONG gDnLoopTurns;	// run.cpp: the message loop's turns, for the hang watch (dn_netplay.cpp DnHangWatch)
