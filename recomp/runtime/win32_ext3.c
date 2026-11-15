/* Larger Win32 layer, part 3: the remaining small pieces a big program asks for while it
 * starts: resources, atoms, hooks, sockets (no network), OLE strings, and what a missing
 * sound library answers. */
#include "win32_ext.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* ---------------------------------------------------------------- answers of functions that are not provided */
static uint64_t missing_ret(const char *dll, const char *name) {
  (void)name;
  if (!strncasecmp(dll, "fmod", 4)) return 28;            /* FMOD_ERR_INTERNAL: the sound library is not there */
  return 0;
}
static void __attribute__((constructor)) ext3_init(void) { rt_missing_ret = missing_ret; }

/* ---------------------------------------------------------------- kernel32 leftovers */
API(KERNEL32, FindResourceW) { x_seterr(1813); RET(0); }
API(KERNEL32, FindResourceA) { x_seterr(1813); RET(0); }
API(KERNEL32, FindResourceExW) { x_seterr(1813); RET(0); }
API(KERNEL32, LoadResource) { RET(0); }
API(KERNEL32, LockResource) { RET(0); }
API(KERNEL32, SizeofResource) { RET(0); }
API(KERNEL32, FreeResource) { RET(0); }
API(KERNEL32, IsBadCodePtr) { RET(A0 == 0); }
API(KERNEL32, AddAtomA) { RET(0xC010); }
API(KERNEL32, AddAtomW) { RET(0xC010); }
API(KERNEL32, FindAtomA) { RET(0); }
API(KERNEL32, DeleteAtom) { RET(0); }
API(KERNEL32, GlobalAddAtomW) { RET(0xC011); }
API(KERNEL32, GlobalDeleteAtom) { RET(0); }
API(KERNEL32, AttachConsole) { x_seterr(5); RET(0); }
API(KERNEL32, GetConsoleScreenBufferInfo) { x_seterr(6); RET(0); }
API(KERNEL32, FillConsoleOutputCharacterW) { RET(0); }
API(KERNEL32, SetConsoleCursorPosition) { RET(0); }
API(KERNEL32, ReadConsoleOutputCharacterA) { RET(0); }
API(KERNEL32, ReadConsoleW) { if (A3) *(u32u *)P(A3) = 0; RET(0); }
API(KERNEL32, CreatePipe) { x_seterr(5); RET(0); }
API(KERNEL32, PeekNamedPipe) { x_seterr(6); RET(0); }
API(KERNEL32, CreateProcessW) { x_log("CreateProcess %s -> refused", x_wtmp(A1 ? A1 : A0)); x_seterr(2); RET(0); }
API(KERNEL32, CreateProcessA) { x_seterr(2); RET(0); }
API(KERNEL32, ReadDirectoryChangesW) { x_seterr(50); RET(0); }
API(KERNEL32, GetTempFileNameW) {
  static unsigned n;
  char name[700];
  snprintf(name, sizeof name, "%s\\%s%04x.tmp", x_wtmp(A0), x_wtmp(A1), ++n);
  x_u2w(name, P(A3), 260);
  RET(n);
}
API(KERNEL32, FreeLibraryAndExitThread) { c->r[RCX] = A1; { void imp_KERNEL32_ExitThread(CPU *); imp_KERNEL32_ExitThread(c); } }
API(KERNEL32, GetCurrentPackageId) { RET(15700); }       /* APPMODEL_ERROR_NO_PACKAGE */
API(KERNEL32, AreFileApisANSI) { RET(1); }
API(KERNEL32, FlushProcessWriteBuffers) { RET(0); }
API(KERNEL32, GetCurrentProcessorNumber) { RET(0); }
API(KERNEL32, GetDateFormatEx) { if (A5) *(wch *)P(A4) = 0; RET(1); }
API(KERNEL32, GetTimeFormatEx) { if (A5) *(wch *)P(A4) = 0; RET(1); }
API(WINMM, timeGetDevCaps) { u32u *t = P(A0); t[0] = 1; t[1] = 1000000; RET(0); }

/* ---------------------------------------------------------------- user32 leftovers */
API(USER32, SetWindowsHookExW) { RET(0x400C0001); }
API(USER32, SetWindowsHookExA) { RET(0x400C0001); }
API(USER32, UnhookWindowsHookEx) { RET(1); }
API(USER32, CallNextHookEx) { RET(0); }
API(USER32, GetSysColor) { RET(A0 == 5 || A0 == 15 ? 0xF0F0F0 : 0); }
API(USER32, GetSysColorBrush) { RET(0xB2050010 + A0); }
API(USER32, MsgWaitForMultipleObjectsEx) { usleep(1000); RET(258); }
API(USER32, GetMessagePos) { RET(0); }
API(USER32, GetMessageTime) { RET(0); }
API(USER32, GetCapture) { RET(0); }
API(USER32, GetParent) { RET(0); }
API(USER32, GetAncestor) { RET(A0); }
API(USER32, GetWindow) { RET(0); }
API(USER32, EnableWindow) { RET(0); }
API(USER32, IsWindowEnabled) { RET(1); }
API(USER32, InvalidateRect) { RET(1); }
API(USER32, ValidateRect) { RET(1); }
API(USER32, RedrawWindow) { RET(1); }
API(USER32, BringWindowToTop) { RET(1); }
API(USER32, DestroyCursor) { RET(1); }
API(USER32, DestroyIcon) { RET(1); }
API(USER32, CreateIconIndirect) { RET(0x1C0A0005); }
API(USER32, GetKeyboardLayoutNameW) { x_u2w("00000409", P(A0), 9); RET(1); }
API(USER32, GetKeyNameTextW) { if (A2) *(wch *)P(A1) = 0; RET(0); }
API(USER32, VkKeyScanW) { RET(0xFFFF); }
API(USER32, RegisterClipboardFormatW) { RET(0xC200); }
API(USER32, RegisterDeviceNotificationW) { RET(0xDE710001); }
API(USER32, UnregisterDeviceNotification) { RET(1); }
API(USER32, GetCursorInfo) { u32u *p = P(A0); p[1] = 1; RET(1); }
API(USER32, GetClassInfoW) { RET(0); }
API(USER32, GetClassNameW) { if (A2) *(wch *)P(A1) = 0; RET(0); }
API(USER32, GetWindowTextW) { if (A2) *(wch *)P(A1) = 0; RET(0); }
API(USER32, GetWindowTextLengthW) { RET(0); }
API(USER32, GetPropW) { RET(0); }
API(USER32, SetRect) { u32u *r = P(A0); r[0] = (uint32_t)A1; r[1] = (uint32_t)A2; r[2] = (uint32_t)A3; r[3] = (uint32_t)A4; RET(1); }
API(USER32, SetRectEmpty) { memset(P(A0), 0, 16); RET(1); }
API(USER32, CopyRect) { memcpy(P(A0), P(A1), 16); RET(1); }
API(USER32, IsRectEmpty) { int32_t *r = P(A0); RET(r[2] <= r[0] || r[3] <= r[1]); }
API(USER32, OffsetRect) { int32_t *r = P(A0); r[0] += (int32_t)A1; r[2] += (int32_t)A1; r[1] += (int32_t)A2; r[3] += (int32_t)A2; RET(1); }
API(USER32, InflateRect) { int32_t *r = P(A0); r[0] -= (int32_t)A1; r[2] += (int32_t)A1; r[1] -= (int32_t)A2; r[3] += (int32_t)A2; RET(1); }
API(USER32, PtInRect) { int32_t *r = P(A0); int32_t x = (int32_t)A1, y = (int32_t)(A1 >> 32); RET(x >= r[0] && x < r[2] && y >= r[1] && y < r[3]); }
API(USER32, GetDialogBaseUnits) { RET(0x00100008); }
API(USER32, GetCaretBlinkTime) { RET(500); }
API(USER32, MessageBeep) { RET(1); }
API(USER32, FlashWindowEx) { RET(0); }
API(USER32, GetProcessDefaultLayout) { *(u32u *)P(A0) = 0; RET(1); }
API(USER32, GetClipboardSequenceNumber) { RET(0); }
API(USER32, IsClipboardFormatAvailable) { RET(0); }
API(GDI32, CreateCompatibleDC) { RET(0xDC000002); }
API(GDI32, DeleteDC) { RET(1); }
API(GDI32, SelectObject) { RET(0x570C0001); }
API(GDI32, CreateFontIndirectW) { RET(0xF0270001); }
API(GDI32, GetObjectW) { memset(P(A2), 0, (uint32_t)A1); RET(0); }
API(GDI32, GetTextMetricsW) { memset(P(A1), 0, 60); *(u32u *)P(A1) = 16; RET(1); }
API(GDI32, GetTextExtentPoint32W) { u32u *s = P(A3); s[0] = (uint32_t)A2 * 8; s[1] = 16; RET(1); }
API(GDI32, GdiFlush) { RET(1); }
API(UXTHEME, IsAppThemed) { RET(0); }
API(UXTHEME, IsThemeActive) { RET(0); }
API(UXTHEME, OpenThemeData) { RET(0); }
API(UXTHEME, SetWindowTheme) { RET(0); }
API(COMCTL32, ord17) { RET(1); }                           /* InitCommonControls */
API(COMCTL32, InitCommonControlsEx) { RET(1); }
API(SHELL32, SHGetMalloc) { RET(0x80004005u); }
API(SHELL32, DragAcceptFiles) { RET(0); }
API(ADVAPI32, GetTokenInformation) { x_seterr(6); RET(0); }
API(ADVAPI32, IsValidSid) { RET(0); }
API(RPCRT4, UuidCreate) { FILE *f = fopen("/dev/urandom", "rb"); if (f) { if (fread(P(A0), 1, 16, f) != 16) memset(P(A0), 0x42, 16); fclose(f); } RET(0); }
API(RPCRT4, UuidToStringW) { *(u64u *)P(A1) = 0; RET(8); }
API(RPCRT4, RpcStringFreeW) { RET(0); }

/* ---------------------------------------------------------------- OLE strings (imported by ordinal) */
API(OLEAUT32, ord2) {                                      /* SysAllocString */
  if (!A0) RET(0);
  size_t n = x_wlen(P(A0));
  uint32_t *b = x_alloc(n * 2 + 2 + 8, 1);
  b[1] = (uint32_t)(n * 2);
  memcpy(b + 2, P(A0), n * 2);
  RET(b + 2);
}
API(OLEAUT32, ord6) { if (A0) x_free((uint32_t *)P(A0) - 2); RET(0); }   /* SysFreeString */
API(OLEAUT32, ord8) { memset(P(A0), 0, 24); RET(0); }                    /* VariantInit */
API(OLEAUT32, ord9) { memset(P(A0), 0, 24); RET(0); }                    /* VariantClear */

/* ---------------------------------------------------------------- sockets: the machine has no network */
static __thread uint32_t t_wsaerr;
API(WS2_32, ord115) { unsigned char *d = P(A1); memset(d, 0, 408); d[0] = 2; d[1] = 2; d[2] = 2; d[3] = 2; RET(0); }   /* WSAStartup */
API(WS2_32, ord116) { RET(0); }                                                  /* WSACleanup */
API(WS2_32, ord111) { RET(t_wsaerr); }                                           /* WSAGetLastError */
API(WS2_32, ord112) { t_wsaerr = (uint32_t)A0; RET(0); }                         /* WSASetLastError */
API(WS2_32, ord23) { t_wsaerr = 10050; RET(INVALID_HANDLE); }                    /* socket: network is down */
API(WS2_32, ord3) { RET(0); }                                                    /* closesocket */
API(WS2_32, ord4) { t_wsaerr = 10050; RET(0xFFFFFFFFu); }                        /* connect */
API(WS2_32, ord2) { t_wsaerr = 10050; RET(0xFFFFFFFFu); }                        /* bind */
API(WS2_32, ord10) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                       /* ioctlsocket */
API(WS2_32, ord16) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                       /* recv */
API(WS2_32, ord19) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                       /* send */
API(WS2_32, ord18) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                       /* select */
API(WS2_32, ord21) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                       /* setsockopt */
API(WS2_32, ord7) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                        /* getsockopt */
API(WS2_32, ord22) { RET(0); }                                                   /* shutdown */
API(WS2_32, ord5) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                        /* getpeername */
API(WS2_32, ord6) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }                        /* getsockname */
API(WS2_32, ord9) { RET(htons((uint16_t)A0)); }                                  /* htons */
API(WS2_32, ord15) { RET(ntohs((uint16_t)A0)); }                                 /* ntohs */
API(WS2_32, ord8) { RET(htonl((uint32_t)A0)); }                                  /* htonl */
API(WS2_32, ord14) { RET(ntohl((uint32_t)A0)); }                                 /* ntohl */
API(WS2_32, ord11) { RET(inet_addr(P(A0))); }                                    /* inet_addr */
API(WS2_32, ord12) { static __thread char b[20]; uint32_t a = (uint32_t)A0; snprintf(b, sizeof b, "%u.%u.%u.%u", a & 255, (a >> 8) & 255, (a >> 16) & 255, a >> 24); RET(b); }   /* inet_ntoa */
API(WS2_32, ord51) { t_wsaerr = 11001; RET(0); }                                 /* gethostbyaddr */
API(WS2_32, ord52) { t_wsaerr = 11001; RET(0); }                                 /* gethostbyname */
API(WS2_32, ord55) { RET(0); }                                                   /* getservbyname */
API(WS2_32, ord56) { RET(0); }                                                   /* getservbyport */
API(WS2_32, ord57) { strcpy(P(A0), "android"); RET(0); }                         /* gethostname */
API(WS2_32, ord151) { RET(0); }                                                  /* __WSAFDIsSet */
API(WS2_32, WSACreateEvent) { RET(x_new_event(1, 0)); }
API(WS2_32, WSACloseEvent) { RET(1); }
API(WS2_32, WSASetEvent) { x_set_event(A0, 1); RET(1); }
API(WS2_32, WSAResetEvent) { x_set_event(A0, 0); RET(1); }
API(WS2_32, WSAEventSelect) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }
API(WS2_32, WSAEnumNetworkEvents) { t_wsaerr = 10038; RET(0xFFFFFFFFu); }
API(WS2_32, WSAWaitForMultipleEvents) { usleep(1000); RET(258); }
