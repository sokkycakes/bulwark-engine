/* Bulwark engine - starting a dedicated server on this machine from the
 * client (docs/spec/lobby.md, "Dedicated hosting").
 *
 * The lobby's "Dedicated server" type runs the dedicated server program in
 * the background instead of a listen server: the same base and game
 * directories, a free UDP port, and the lobby's settings as a config it
 * writes to the player's game directory (lobby_dedicated.cfg, run with
 * +exec after the program's own start-up). The program's output goes to
 * dedicated.log beside it. The server keeps running when this client
 * leaves, as a dedicated server does; "ded_stop" stops the one this client
 * started, and "rcon" reaches it (the lobby sets rcon_password and
 * rcon_address for the host).
 *
 * Which program: ded_exe when set, else bulwark-ded beside this program,
 * else this program with -dedicated. On Windows the program runs with no
 * console window, its standard input a pipe that ded_stop writes "quit" to
 * (so players are told, as SIGTERM does on POSIX) before it is ended
 * outright. ISC licence, see LICENSE. */
#include "dedlaunch.h"
#include "../common/cmd.h"
#include "../common/cvar.h"
#include "../common/fs.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__3DS__) || defined(__NDS__) || defined(__EMSCRIPTEN__) || (defined(_WIN32) && defined(NXDK))
#define DED_NO_PROCESSES
#elif defined(_WIN32)
#define DED_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static cvar_t *ded_exe, *ded_port;

#ifdef DED_NO_PROCESSES

int DedLaunch_Start(const char *commands, char *err, size_t errsize)
{
	(void)commands;
	Str_Copy(err, "This platform can't start a dedicated server; host a listen server instead", errsize);
	return 0;
}
bool DedLaunch_Supported(void) { return false; }
bool DedLaunch_Running(void) { return false; }
int DedLaunch_Port(void) { return 0; }
int DedLaunch_Listening(void) { return 0; }
void DedLaunch_Stop(void) {}

#else

#define DED_EXE_NAME "bulwark-ded"

#ifdef DED_WIN32

#undef DED_EXE_NAME
#define DED_EXE_NAME "bulwark-ded.exe"

static HANDLE child = NULL, child_stdin = NULL;
static DWORD child_pid;
static int child_port;

static bool executable(const char *path)
{
	DWORD a;
	if (!path[0])
		return false;
	a = GetFileAttributesA(path);
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* this program's path, with '/' (as the engine's readlink shim gives it) */
static bool self_path(char *out, size_t size)
{
	DWORD n = GetModuleFileNameA(NULL, out, (DWORD)size);
	if (n == 0 || n >= size)
		return false;
	for (DWORD i = 0; i < n; i++)
		if (out[i] == '\\')
			out[i] = '/';
	return true;
}

/* one UDP bind, tried and let go again */
static bool can_bind(int family, int port)
{
	struct sockaddr_in6 a6;
	struct sockaddr_in a4;
	DWORD off = 0;
	bool ok;
	SOCKET s = socket(family, SOCK_DGRAM, 0);
	if (s == INVALID_SOCKET)
		return family == AF_INET6; /* no IPv6 here: the IPv4 try decides */
	if (family == AF_INET6) {
		/* dual-stack, the way the server binds (src/net/net.c) */
		setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof(off));
		memset(&a6, 0, sizeof(a6));
		a6.sin6_family = AF_INET6;
		a6.sin6_addr = in6addr_any;
		a6.sin6_port = htons((u_short)port);
		ok = bind(s, (struct sockaddr *)&a6, sizeof(a6)) == 0;
	} else {
		memset(&a4, 0, sizeof(a4));
		a4.sin_family = AF_INET;
		a4.sin_addr.s_addr = htonl(INADDR_ANY);
		a4.sin_port = htons((u_short)port);
		ok = bind(s, (struct sockaddr *)&a4, sizeof(a4)) == 0;
	}
	closesocket(s);
	return ok;
}

/* Windows lets an IPv4 socket and a dual-stack one have the same port, and
 * IPv4 packets then go to the IPv4 one: the port has to be free for both.
 * (A lobby's own socket is IPv4, a game's server socket is dual-stack.) */
static bool port_free(int port)
{
	WSADATA wsa;
	bool ok;
	if (WSAStartup(MAKEWORD(2, 2), &wsa))
		return false;
	ok = can_bind(AF_INET6, port) && can_bind(AF_INET, port);
	WSACleanup();
	return ok;
}

static void forget_child(void)
{
	if (child_stdin)
		CloseHandle(child_stdin);
	if (child)
		CloseHandle(child);
	child = child_stdin = NULL;
}

bool DedLaunch_Running(void)
{
	DWORD code;
	if (!child)
		return false;
	if (WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
		GetExitCodeProcess(child, &code);
		Con_Printf("dedicated server (pid %lu) stopped, exit code %lu\n", (unsigned long)child_pid,
		           (unsigned long)code);
		forget_child();
		return false;
	}
	return true;
}

void DedLaunch_Stop(void)
{
	DWORD wrote;
	if (!DedLaunch_Running())
		return;
	/* "quit" on its console: it tells the players and exits */
	WriteFile(child_stdin, "quit\n", 5, &wrote, NULL);
	if (WaitForSingleObject(child, 1000) != WAIT_OBJECT_0) {
		TerminateProcess(child, 1);
		WaitForSingleObject(child, 2000);
	}
	Con_Printf("dedicated server (pid %lu) stopped\n", (unsigned long)child_pid);
	forget_child();
}

/* one argument for CreateProcess's command line, quoted the way the C
 * runtime splits it (backslashes only count before a quote) */
static void quote_arg(strbuf_t *sb, const char *a)
{
	if (sb->len)
		SB_AppendStr(sb, " ");
	if (a[0] && !strpbrk(a, " \t\n\v\"")) {
		SB_AppendStr(sb, a);
		return;
	}
	SB_AppendStr(sb, "\"");
	for (const char *p = a;; p++) {
		int slashes = 0;
		while (*p == '\\')
			p++, slashes++;
		if (!*p) {
			for (int i = 0; i < slashes * 2; i++)
				SB_AppendStr(sb, "\\");
			break;
		}
		for (int i = 0; i < (*p == '"' ? slashes * 2 + 1 : slashes); i++)
			SB_AppendStr(sb, "\\");
		SB_Append(sb, p, 1);
	}
	SB_AppendStr(sb, "\"");
}

/* starts it; false with err set when it couldn't */
static bool spawn(const char *program, const char **args, const char *logpath, char *err, size_t errsize)
{
	SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	HANDLE in_read = NULL, in_write = NULL, log;
	strbuf_t cmd = {0};
	BOOL ok;

	if (!CreatePipe(&in_read, &in_write, &inherit, 0)) {
		snprintf(err, errsize, "Couldn't start %s: no pipe (error %lu)", program, (unsigned long)GetLastError());
		return false;
	}
	/* only the server's end goes to it: it must see end of input when
	 * this client exits, and then keeps running */
	SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
	log = CreateFileA(logpath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS,
	                  FILE_ATTRIBUTE_NORMAL, NULL);
	if (log == INVALID_HANDLE_VALUE)
		log = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);

	for (int i = 0; args[i]; i++)
		quote_arg(&cmd, args[i]);

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = in_read;
	si.hStdOutput = log;
	si.hStdError = log;
	memset(&pi, 0, sizeof(pi));
	/* no console window, and its own process group: a Ctrl+C meant for
	 * this game leaves it running */
	ok = CreateProcessA(program, cmd.data, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL,
	                    NULL, &si, &pi);
	SB_Free(&cmd);
	CloseHandle(in_read);
	if (log != INVALID_HANDLE_VALUE)
		CloseHandle(log);
	if (!ok) {
		snprintf(err, errsize, "Couldn't start %s (error %lu)", program, (unsigned long)GetLastError());
		CloseHandle(in_write);
		return false;
	}
	CloseHandle(pi.hThread);
	if (DedLaunch_Running())
		forget_child(); /* the earlier one keeps running, as on POSIX */
	child = pi.hProcess;
	child_stdin = in_write;
	child_pid = pi.dwProcessId;
	return true;
}

#define CHILD_PID ((unsigned long)child_pid)

#else

static pid_t child = -1;
static int child_port;

static bool executable(const char *path)
{
	struct stat st;
	return path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, X_OK) == 0;
}

/* this program's path */
static bool self_path(char *out, size_t size)
{
	ssize_t n = readlink("/proc/self/exe", out, size - 1);
	if (n <= 0)
		return false;
	out[n] = 0;
	return true;
}

static bool port_free(int port)
{
	struct sockaddr_in a;
	int s = socket(AF_INET6, SOCK_DGRAM, 0);
	bool ok;
	/* the way the server binds (src/net/net.c): dual-stack IPv6 */
	if (s >= 0) {
		struct sockaddr_in6 a6;
		int off = 0;
		setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
		memset(&a6, 0, sizeof(a6));
		a6.sin6_family = AF_INET6;
		a6.sin6_addr = in6addr_any;
		a6.sin6_port = htons((uint16_t)port);
		ok = bind(s, (struct sockaddr *)&a6, sizeof(a6)) == 0;
		close(s);
		return ok;
	}
	s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return false;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	a.sin_port = htons((uint16_t)port);
	ok = bind(s, (struct sockaddr *)&a, sizeof(a)) == 0;
	close(s);
	return ok;
}

bool DedLaunch_Running(void)
{
	int status;
	if (child <= 0)
		return false;
	if (waitpid(child, &status, WNOHANG) == child) {
		Con_Printf("dedicated server (pid %d) stopped%s\n", (int)child,
		           WIFEXITED(status) ? va(", exit code %d", WEXITSTATUS(status)) : "");
		child = -1;
		return false;
	}
	return true;
}

void DedLaunch_Stop(void)
{
	if (!DedLaunch_Running())
		return;
	kill(child, SIGTERM);
	for (int i = 0; i < 50 && waitpid(child, NULL, WNOHANG) == 0; i++)
		usleep(20000);
	if (waitpid(child, NULL, WNOHANG) == 0) {
		kill(child, SIGKILL);
		waitpid(child, NULL, 0);
	}
	Con_Printf("dedicated server (pid %d) stopped\n", (int)child);
	child = -1;
}

static bool spawn(const char *program, const char **args, const char *logpath, char *err, size_t errsize)
{
	pid_t pid = fork();
	if (pid == 0) {
		int nul = open("/dev/null", O_RDONLY);
		int log = open(logpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (nul >= 0)
			dup2(nul, 0);
		if (log >= 0) {
			dup2(log, 1);
			dup2(log, 2);
		}
		/* its own process group: a ctrl-C in this terminal leaves it running */
		setsid();
		for (int fd = 3; fd < 1024; fd++)
			close(fd);
		execv(program, (char *const *)args);
		_exit(127);
	}
	if (pid < 0) {
		snprintf(err, errsize, "Couldn't start %s: %s", program, strerror(errno));
		return false;
	}
	child = pid;
	return true;
}

#define CHILD_PID ((unsigned long)child)

#endif

/* the program and whether it needs -dedicated */
static bool find_program(char *out, size_t size, bool *needflag)
{
	char self[1024], *slash;
	*needflag = false;
	if (ded_exe->string[0]) {
		Str_Copy(out, ded_exe->string, size);
		return executable(out);
	}
	if (!self_path(self, sizeof(self)) || !(slash = strrchr(self, '/')))
		return false;
	snprintf(out, size, "%.*s/" DED_EXE_NAME, (int)BW_MIN(900, slash - self), self);
	if (executable(out))
		return true;
	Str_Copy(out, self, size);
	*needflag = true;
	return true;
}

/* offered only when there is a program to start: without /proc (macOS and
 * the BSDs) this program can't find itself, so ded_exe has to name one */
bool DedLaunch_Supported(void)
{
	char program[1024];
	bool needflag;
	return ded_exe && find_program(program, sizeof(program), &needflag);
}

int DedLaunch_Port(void) { return DedLaunch_Running() ? child_port : 0; }

/* the server prints the port it really got ("UDP server listening on port
 * N"), which is the next one up when another program took ours since the
 * check: read it from its log */
static char child_log[1024];
static int child_listening;

int DedLaunch_Listening(void)
{
	char line[256];
	FILE *f;
	if (!DedLaunch_Running())
		return 0;
	if (child_listening || !child_log[0] || !(f = fopen(child_log, "r")))
		return child_listening;
	while (fgets(line, sizeof(line), f)) {
		const char *p = strstr(line, "UDP server listening on port ");
		int port;
		if (p && sscanf(p + 29, "%d", &port) == 1 && port > 0 && port < 65536) {
			child_listening = port;
			break;
		}
	}
	fclose(f);
	if (child_listening && child_listening != child_port) {
		Con_Printf("dedicated server: port %d was taken, it is on port %d\n", child_port, child_listening);
		child_port = child_listening;
	}
	return child_listening;
}

int DedLaunch_Start(const char *commands, char *err, size_t errsize)
{
	char program[1024], cfgpath[1024], logpath[1024], portstr[16];
	const char *args[64];
	int n = 0, port = 0, lobbyport = Cvar_Find("lobby_port") ? Cvar_Find("lobby_port")->ivalue : 0;
	char lobbyportstr[16];
	bool needflag;
	FILE *f;

	if (!find_program(program, sizeof(program), &needflag)) {
		snprintf(err, errsize, "No dedicated server program (" DED_EXE_NAME ") was found%s%s",
		         ded_exe->string[0] ? " at " : "", ded_exe->string);
		return 0;
	}
	for (int p = BW_MAX(1, ded_port->ivalue); p < BW_MAX(1, ded_port->ivalue) + 32 && p < 65536; p++)
		/* never the lobby's own port, whatever the system says of it */
		if (p != lobbyport && port_free(p)) {
			port = p;
			break;
		}
	if (!port) {
		snprintf(err, errsize, "No free UDP port from %d for the dedicated server", ded_port->ivalue);
		return 0;
	}
	/* the settings, as a config the server runs after its own start-up */
	if (!FS_WritePath("lobby_dedicated.cfg", cfgpath, sizeof(cfgpath)) || !FS_CreatePath(cfgpath) ||
	    !(f = fopen(cfgpath, "w"))) {
		snprintf(err, errsize, "Couldn't write lobby_dedicated.cfg");
		return 0;
	}
	fprintf(f, "// written by the lobby for the dedicated server it starts\n%s\nset sv_port %d\n", commands, port);
	fclose(f);
	if (!FS_WritePath("dedicated.log", logpath, sizeof(logpath)))
#ifdef DED_WIN32
		Str_Copy(logpath, "NUL", sizeof(logpath));
#else
		Str_Copy(logpath, "/dev/null", sizeof(logpath));
#endif

	args[n++] = program;
	if (needflag)
		args[n++] = "-dedicated";
	args[n++] = "-basedir";
	args[n++] = FS_BaseDir();
	for (int i = 0; i < FS_NumGameDirs() && n < 48; i++) {
		args[n++] = "-game";
		args[n++] = FS_GameDirAt(i);
	}
	if (FS_UserDir()[0]) {
		args[n++] = "-userdir";
		args[n++] = FS_UserDir();
	}
	if (FS_EngineDir() && FS_EngineDir()[0]) {
		args[n++] = "-enginedata";
		args[n++] = FS_EngineDir();
	}
	args[n++] = "+set";
	args[n++] = "sv_port";
	snprintf(portstr, sizeof(portstr), "%d", port);
	args[n++] = portstr;
	/* its own next-free-port search passes over this one too */
	snprintf(lobbyportstr, sizeof(lobbyportstr), "%d", lobbyport);
	args[n++] = "+set";
	args[n++] = "lobby_port";
	args[n++] = lobbyportstr;
	args[n++] = "+exec";
	args[n++] = "lobby_dedicated.cfg";
	args[n] = NULL;

	if (DedLaunch_Running())
		Con_Printf("^3a dedicated server this game started (pid %lu, port %d) is still running; starting another\n",
		           CHILD_PID, child_port);
	if (!spawn(program, args, logpath, err, errsize))
		return 0;
	child_port = port;
	child_listening = 0;
	Str_Copy(child_log, logpath, sizeof(child_log));
	Con_Printf("dedicated server: started %s%s (pid %lu) on port %d; its output is in %s\n", program,
	           needflag ? " -dedicated" : "", CHILD_PID, port, logpath);
	return port;
}

#endif

static void DedStop_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	if (!DedLaunch_Running())
		Con_Printf("no dedicated server started by this game is running\n");
	DedLaunch_Stop();
}

static void DedStatus_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	if (DedLaunch_Running())
		Con_Printf("dedicated server running on port %d\n", DedLaunch_Port());
	else
		Con_Printf("no dedicated server started by this game is running\n");
}

void DedLaunch_Init(void)
{
	ded_exe = Cvar_Get("ded_exe", "", CVAR_ARCHIVE,
	                   "The dedicated server program the lobby starts; empty: bulwark-ded beside this program");
	ded_port = Cvar_Get("ded_port", "27500", 0, "First UDP port tried for a dedicated server the lobby starts");
	Cmd_AddD("ded_stop", DedStop_f, "Stop the dedicated server this game started");
	Cmd_AddD("ded_status", DedStatus_f, "Whether the dedicated server this game started is running");
}
