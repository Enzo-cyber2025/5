#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <winsock2.h>
#include <windows.h>
#include <commdlg.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <wchar.h>
#include <wctype.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shell32.lib")

#define APP_TITLE L"RoadLink | Android Auto USB"
#define HTTP_PORT 8765
#define MAX_HTTP 8192

enum { ID_DHU_PATH=1001, ID_BROWSE, ID_TOKEN, ID_COPY, ID_CONNECT, ID_STOP, ID_OVERLAY, ID_X, ID_Y, ID_WIDTH, ID_HEIGHT };
#define IDR_ROADLINK_MOD 201

static HINSTANCE g_instance;
static HWND g_window, g_status, g_path, g_token;
static HWND g_x, g_y, g_width, g_height;
static HFONT g_font, g_font_bold;
static WCHAR g_config[MAX_PATH];
static WCHAR g_dhu[MAX_PATH * 2];
static char g_token_value[65];
static int g_ox=120, g_oy=120, g_ow=800, g_oh=480;
static HANDLE g_dhu_process;
static CRITICAL_SECTION g_lock;
static volatile LONG g_server_ready=0;
typedef struct { HWND result; } SearchWindow;
static BOOL CALLBACK enum_proc(HWND hwnd, LPARAM lp);

static void set_status(const WCHAR *text) {
  if (g_status) SetWindowTextW(g_status, text);
}

static void make_config_path(void) {
  WCHAR local[MAX_PATH];
  DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
  if (!n || n >= MAX_PATH) {
    SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, local);
  }
  swprintf_s(g_config, MAX_PATH, L"%s\\RoadLink", local);
  CreateDirectoryW(g_config, NULL);
  wcscat_s(g_config, MAX_PATH, L"\\companion.ini");
}

static void locate_dhu(WCHAR *out, size_t cap) {
  WCHAR roots[3][MAX_PATH];
  WCHAR env[MAX_PATH];
  size_t i;
  roots[0][0]=0; roots[1][0]=0; roots[2][0]=0;
  GetEnvironmentVariableW(L"ANDROID_SDK_ROOT", roots[0], MAX_PATH);
  if (!roots[0][0]) GetEnvironmentVariableW(L"ANDROID_HOME", roots[0], MAX_PATH);
  GetEnvironmentVariableW(L"ANDROID_HOME", roots[1], MAX_PATH);
  env[0]=0; GetEnvironmentVariableW(L"LOCALAPPDATA", env, MAX_PATH);
  if (env[0]) swprintf_s(roots[2], MAX_PATH, L"%s\\Android\\Sdk", env);
  out[0]=0;
  for (i=0; i<3; ++i) {
    if (!roots[i][0]) continue;
    swprintf_s(out, cap, L"%s\\extras\\google\\auto\\desktop-head-unit.exe", roots[i]);
    if (_waccess(out, 0)==0) return;
  }
  out[0]=0;
}

static void generate_token(void) {
  BYTE bytes[24];
  static const char hex[]="0123456789abcdef";
  size_t i;
  if (BCryptGenRandom(NULL, bytes, (ULONG)sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0) {
    LARGE_INTEGER seed; QueryPerformanceCounter(&seed); srand((unsigned int)(seed.LowPart ^ GetTickCount()));
    for (i=0; i<sizeof(bytes); ++i) bytes[i]=(BYTE)(rand() & 255);
  }
  for (i=0; i<sizeof(bytes); ++i) { g_token_value[i*2]=hex[bytes[i]>>4]; g_token_value[i*2+1]=hex[bytes[i]&15]; }
  g_token_value[48]=0;
}

static void load_config(void) {
  WCHAR value[MAX_PATH * 2], token_w[65];
  make_config_path();
  GetPrivateProfileStringW(L"RoadLink", L"DhuPath", L"", g_dhu, (DWORD)(sizeof(g_dhu)/sizeof(g_dhu[0])), g_config);
  if (!g_dhu[0] || _waccess(g_dhu, 0)!=0) locate_dhu(g_dhu, sizeof(g_dhu)/sizeof(g_dhu[0]));
  GetPrivateProfileStringW(L"RoadLink", L"Token", L"", token_w, 65, g_config);
  WideCharToMultiByte(CP_ACP,0,token_w,-1,g_token_value,(int)sizeof(g_token_value),NULL,NULL);
  if (strlen(g_token_value)<32) generate_token();
  GetPrivateProfileStringW(L"RoadLink", L"OverlayX", L"120", value, MAX_PATH, g_config); g_ox=_wtoi(value);
  GetPrivateProfileStringW(L"RoadLink", L"OverlayY", L"120", value, MAX_PATH, g_config); g_oy=_wtoi(value);
  GetPrivateProfileStringW(L"RoadLink", L"OverlayWidth", L"800", value, MAX_PATH, g_config); g_ow=_wtoi(value);
  GetPrivateProfileStringW(L"RoadLink", L"OverlayHeight", L"480", value, MAX_PATH, g_config); g_oh=_wtoi(value);
}

static void save_config(void) {
  WCHAR value[32], token_w[65];
  if (g_path) GetWindowTextW(g_path, g_dhu, (int)(sizeof(g_dhu)/sizeof(g_dhu[0])));
  WritePrivateProfileStringW(L"RoadLink", L"DhuPath", g_dhu, g_config);
  MultiByteToWideChar(CP_ACP,0,g_token_value,-1,token_w,65);
  WritePrivateProfileStringW(L"RoadLink", L"Token", token_w, g_config);
  if (g_x) { GetWindowTextW(g_x,value,32); g_ox=_wtoi(value); }
  if (g_y) { GetWindowTextW(g_y,value,32); g_oy=_wtoi(value); }
  if (g_width) { GetWindowTextW(g_width,value,32); g_ow=_wtoi(value); }
  if (g_height) { GetWindowTextW(g_height,value,32); g_oh=_wtoi(value); }
  swprintf_s(value,32,L"%d",g_ox); WritePrivateProfileStringW(L"RoadLink",L"OverlayX",value,g_config);
  swprintf_s(value,32,L"%d",g_oy); WritePrivateProfileStringW(L"RoadLink",L"OverlayY",value,g_config);
  swprintf_s(value,32,L"%d",g_ow); WritePrivateProfileStringW(L"RoadLink",L"OverlayWidth",value,g_config);
  swprintf_s(value,32,L"%d",g_oh); WritePrivateProfileStringW(L"RoadLink",L"OverlayHeight",value,g_config);
}

static HWND add_control(DWORD ex, const WCHAR *klass, const WCHAR *text, DWORD style, int x,int y,int w,int h,int id) {
  HWND hnd=CreateWindowExW(ex,klass,text,WS_CHILD|WS_VISIBLE|style,x,y,w,h,g_window,(HMENU)(INT_PTR)id,g_instance,NULL);
  if (hnd && g_font) SendMessageW(hnd,WM_SETFONT,(WPARAM)g_font,TRUE);
  return hnd;
}

static BOOL install_mod(void) {
  WCHAR documents[MAX_PATH], game_folder[MAX_PATH], mods[MAX_PATH], destination[MAX_PATH];
  HRSRC resource; HGLOBAL loaded; const void *bytes; DWORD size, written; HANDLE output;
  if (SHGetFolderPathW(NULL,CSIDL_PERSONAL,NULL,SHGFP_TYPE_CURRENT,documents)!=S_OK) {
    set_status(L"Nao encontrei a pasta Documentos do Windows."); return FALSE;
  }
  swprintf_s(game_folder,MAX_PATH,L"%s\\BeamNG.drive",documents);
  swprintf_s(mods,MAX_PATH,L"%s\\mods",game_folder);
  CreateDirectoryW(game_folder,NULL);
  CreateDirectoryW(mods,NULL);
  if (GetFileAttributesW(mods)==INVALID_FILE_ATTRIBUTES) {
    set_status(L"Nao consegui criar Documentos\\BeamNG.drive\\mods."); return FALSE;
  }
  swprintf_s(destination,MAX_PATH,L"%s\\RoadLink-BeamNG.zip",mods);
  resource=FindResourceW(g_instance,MAKEINTRESOURCEW(IDR_ROADLINK_MOD),RT_RCDATA);
  if (!resource) { set_status(L"O mod nao foi incluido neste executavel."); return FALSE; }
  loaded=LoadResource(g_instance,resource); size=SizeofResource(g_instance,resource); bytes=LockResource(loaded);
  if (!bytes || !size) { set_status(L"Nao consegui ler o mod incorporado."); return FALSE; }
  output=CreateFileW(destination,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
  if (output==INVALID_HANDLE_VALUE) { set_status(L"Nao consegui gravar o ZIP na pasta de mods do BeamNG."); return FALSE; }
  if (!WriteFile(output,bytes,size,&written,NULL) || written!=size) {
    CloseHandle(output); DeleteFileW(destination); set_status(L"Falha ao copiar o mod para BeamNG.drive\\mods."); return FALSE;
  }
  CloseHandle(output);
  set_status(L"Mod instalado no BeamNG. Abrindo Android Auto USB...");
  return TRUE;
}

static BOOL launch_dhu(void) {
  WCHAR cmd[MAX_PATH*2+32], folder[MAX_PATH*2];
  STARTUPINFOW si; PROCESS_INFORMATION pi;
  EnterCriticalSection(&g_lock);
  if (g_dhu_process && WaitForSingleObject(g_dhu_process,0)==WAIT_TIMEOUT) {
    LeaveCriticalSection(&g_lock); set_status(L"DHU já está aberto. Aceite a projeção no telefone."); return TRUE;
  }
  if (g_dhu_process) { CloseHandle(g_dhu_process); g_dhu_process=NULL; }
  if (g_path) GetWindowTextW(g_path,g_dhu,(int)(sizeof(g_dhu)/sizeof(g_dhu[0])));
  if (!g_dhu[0] || _waccess(g_dhu,0)!=0) {
    LeaveCriticalSection(&g_lock); set_status(L"Não encontrei o DHU. Selecione desktop-head-unit.exe do DHU 2.x."); return FALSE;
  }
  save_config();
  swprintf_s(cmd,MAX_PATH*2+32,L"\"%s\" --usb",g_dhu);
  wcscpy_s(folder,MAX_PATH*2,g_dhu);
  { WCHAR *slash=wcsrchr(folder,L'\\'); if (slash) *slash=0; }
  ZeroMemory(&si,sizeof(si)); ZeroMemory(&pi,sizeof(pi)); si.cb=sizeof(si);
  if (!CreateProcessW(NULL,cmd,NULL,NULL,FALSE,CREATE_NEW_PROCESS_GROUP,NULL,folder,&si,&pi)) {
    LeaveCriticalSection(&g_lock); set_status(L"Falha ao abrir o DHU. Confira se o executável é a versão 2.x."); return FALSE;
  }
  CloseHandle(pi.hThread); g_dhu_process=pi.hProcess;
  LeaveCriticalSection(&g_lock);
  set_status(L"DHU iniciado em USB/AOA. Desbloqueie o telefone e aceite Android Auto, se solicitado.");
  return TRUE;
}

static HWND find_dhu_window(void) {
  SearchWindow search={NULL};
  EnumWindows(enum_proc,(LPARAM)&search);
  return search.result;
}

static BOOL CALLBACK enum_proc(HWND hwnd, LPARAM lp) {
  SearchWindow *search=(SearchWindow*)lp;
  WCHAR title[256], lower[256];
  if (!IsWindowVisible(hwnd) || !GetWindowTextW(hwnd,title,256)) return TRUE;
  wcscpy_s(lower,256,title); CharLowerBuffW(lower,(DWORD)wcslen(lower));
  if (wcsstr(lower,L"android auto") || wcsstr(lower,L"head unit") || wcsstr(lower,L"desktop head unit")) { search->result=hwnd; return FALSE; }
  return TRUE;
}

static BOOL place_overlay(void) {
  HWND target=find_dhu_window();
  save_config();
  if (!target) { set_status(L"Janela DHU não encontrada. Abra Android Auto primeiro."); return FALSE; }
  if (g_ow<320 || g_oh<200 || g_ow>3840 || g_oh>2160) { set_status(L"Tamanho inválido. Use largura 320–3840 e altura 200–2160."); return FALSE; }
  if (!SetWindowPos(target,HWND_TOPMOST,g_ox,g_oy,g_ow,g_oh,SWP_SHOWWINDOW|SWP_NOACTIVATE)) { set_status(L"O Windows não conseguiu posicionar a janela DHU."); return FALSE; }
  set_status(L"Projeção sobreposta. Ajuste X/Y e tamanho para alinhar com a tela multimídia.");
  return TRUE;
}

static const char *find_ci(const char *haystack,const char *needle) {
  size_t n=strlen(needle); const char *p;
  for (p=haystack; *p; ++p) if (_strnicmp(p,needle,n)==0) return p;
  return NULL;
}
static void header_value(const char *request,const char *name,char *out,size_t cap) {
  const char *p=find_ci(request,name); size_t n=0;
  if (!p) { out[0]=0; return; }
  p+=strlen(name); while (*p==' '||*p=='\t') ++p;
  while (p[n] && p[n]!='\r' && p[n]!='\n' && n+1<cap) ++n;
  memcpy(out,p,n); out[n]=0;
}
static BOOL origin_prefix(const char *origin,const char *prefix) {
  size_t n=strlen(prefix);
  return _strnicmp(origin,prefix,n)==0 && (origin[n]==0 || origin[n]==':' || origin[n]=='/');
}
static BOOL allowed_origin(const char *origin) {
  if (!origin[0]) return TRUE;
  if (strcmp(origin,"null")==0) return TRUE;
  return origin_prefix(origin,"http://ui.apps") || origin_prefix(origin,"http://game") || origin_prefix(origin,"http://localhost") || origin_prefix(origin,"http://127.0.0.1");
}
static void send_all(SOCKET s,const char *data) {
  int total=(int)strlen(data), sent=0;
  while (sent<total) { int n=send(s,data+sent,total-sent,0); if (n<=0) break; sent+=n; }
}
static void respond(SOCKET s,int code,const char *payload,const char *origin) {
  char header[2048]; const char *status=code==200?"OK":code==204?"No Content":code==401?"Unauthorized":code==403?"Forbidden":code==404?"Not Found":"Conflict";
  int length=(int)strlen(payload);
  if (origin[0] && allowed_origin(origin)) {
    _snprintf_s(header,sizeof(header),_TRUNCATE,"HTTP/1.1 %d %s\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: %d\r\nAccess-Control-Allow-Origin: %s\r\nVary: Origin\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\nAccess-Control-Allow-Headers: Content-Type, X-RoadLink-Token\r\nConnection: close\r\n\r\n%s",code,status,length,origin,payload);
  } else {
    _snprintf_s(header,sizeof(header),_TRUNCATE,"HTTP/1.1 %d %s\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s",code,status,length,payload);
  }
  send_all(s,header);
}
static BOOL authorized(const char *request,const char *origin) {
  char token[256]; header_value(request,"X-RoadLink-Token:",token,sizeof(token));
  return allowed_origin(origin) && token[0] && strcmp(token,g_token_value)==0;
}
static BOOL dhu_running(void) {
  BOOL running=FALSE;
  EnterCriticalSection(&g_lock);
  if (g_dhu_process && WaitForSingleObject(g_dhu_process,0)==WAIT_TIMEOUT) running=TRUE;
  LeaveCriticalSection(&g_lock);
  return running;
}
static DWORD WINAPI http_thread(LPVOID unused) {
  SOCKET server; struct sockaddr_in address; (void)unused;
  server=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP); if (server==INVALID_SOCKET) return 1;
  ZeroMemory(&address,sizeof(address)); address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK); address.sin_port=htons(HTTP_PORT);
  if (bind(server,(struct sockaddr*)&address,sizeof(address))==SOCKET_ERROR || listen(server,8)==SOCKET_ERROR) { closesocket(server); return 2; }
  InterlockedExchange(&g_server_ready,1);
  for (;;) {
    SOCKET client=accept(server,NULL,NULL); char request[MAX_HTTP],origin[256],method[16],path[64]; int n;
    if (client==INVALID_SOCKET) continue;
    n=recv(client,request,sizeof(request)-1,0); if (n<=0) { closesocket(client); continue; }
    request[n]=0; origin[0]=0; method[0]=path[0]=0; header_value(request,"Origin:",origin,sizeof(origin));
    sscanf_s(request,"%15s %63s",method,(unsigned)_countof(method),path,(unsigned)_countof(path));
    if (strcmp(method,"OPTIONS")==0) { respond(client,204,"",origin); }
    else if (strcmp(path,"/health")==0 && strcmp(method,"GET")==0) { respond(client,200,"{\"ok\":true,\"service\":\"RoadLink Companion\"}",origin); }
    else if (!allowed_origin(origin)) { respond(client,403,"{\"ok\":false,\"message\":\"Origem nao permitida\"}",origin); }
    else if (!authorized(request,origin)) { respond(client,401,"{\"ok\":false,\"message\":\"Token RoadLink invalido\"}",origin); }
    else if (strcmp(path,"/status")==0 && strcmp(method,"GET")==0) {
      char body[256]; _snprintf_s(body,sizeof(body),_TRUNCATE,"{\"running\":%s,\"dhuConfigured\":%s}",dhu_running()?"true":"false",g_dhu[0]?"true":"false"); respond(client,200,body,origin);
    } else if (strcmp(path,"/launch")==0 && strcmp(method,"POST")==0) {
      BOOL ok=launch_dhu(); respond(client,ok?200:409,ok?"{\"ok\":true,\"message\":\"DHU iniciado em USB/AOA. Aceite a conexao no telefone.\"}":"{\"ok\":false,\"message\":\"Nao foi possivel iniciar o DHU. Confira o caminho e a versao 2.x.\"}",origin);
    } else if (strcmp(path,"/overlay")==0 && strcmp(method,"POST")==0) {
      BOOL ok=place_overlay(); respond(client,ok?200:409,ok?"{\"ok\":true,\"message\":\"Projecao sobreposta ao desktop.\"}":"{\"ok\":false,\"message\":\"Janela DHU nao encontrada ou posicao invalida.\"}",origin);
    } else if (strcmp(path,"/stop")==0 && strcmp(method,"POST")==0) {
      EnterCriticalSection(&g_lock); if (g_dhu_process) { TerminateProcess(g_dhu_process,0); CloseHandle(g_dhu_process); g_dhu_process=NULL; } LeaveCriticalSection(&g_lock);
      respond(client,200,"{\"ok\":true,\"message\":\"DHU encerrado\"}",origin);
    } else { respond(client,404,"{\"ok\":false,\"message\":\"Rota nao encontrada\"}",origin); }
    shutdown(client,SD_BOTH); closesocket(client);
  }
}

static void choose_dhu(void) {
  OPENFILENAMEW ofn; WCHAR path[MAX_PATH*2];
  ZeroMemory(&ofn,sizeof(ofn)); ZeroMemory(path,sizeof(path)); ofn.lStructSize=sizeof(ofn); ofn.hwndOwner=g_window; ofn.lpstrFilter=L"Android Auto DHU 2.x (desktop-head-unit.exe)\0desktop-head-unit.exe\0Executáveis (*.exe)\0*.exe\0Todos os arquivos\0*.*\0\0"; ofn.lpstrFile=path; ofn.nMaxFile=(DWORD)(sizeof(path)/sizeof(path[0])); ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST; ofn.lpstrTitle=L"Selecione desktop-head-unit.exe (versão 2.x)";
  if (GetOpenFileNameW(&ofn)) { SetWindowTextW(g_path,path); save_config(); set_status(L"DHU selecionado. Conecte o telefone por USB e pressione Conectar."); }
}
static void copy_token(void) {
  HGLOBAL mem; char *dest; size_t bytes=strlen(g_token_value)+1;
  if (!OpenClipboard(g_window)) { set_status(L"Nao foi possivel copiar o token."); return; }
  EmptyClipboard(); mem=GlobalAlloc(GMEM_MOVEABLE,bytes);
  if (mem) { dest=(char*)GlobalLock(mem); memcpy(dest,g_token_value,bytes); GlobalUnlock(mem); SetClipboardData(CF_TEXT,mem); }
  CloseClipboard(); set_status(L"Token copiado. Cole em RoadLink > Conexao no BeamNG.");
}

static void create_ui(HWND hwnd) {
  g_window=hwnd;
  g_font=CreateFontW(18,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,L"Segoe UI");
  g_font_bold=CreateFontW(27,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,L"Segoe UI");
  HWND h;
  h=add_control(0,L"STATIC",L"ROADLINK  ·  ANDROID AUTO",SS_LEFT,28,20,700,38,0); if (h) SendMessageW(h,WM_SETFONT,(WPARAM)g_font_bold,TRUE);
  add_control(0,L"STATIC",L"Um clique instala o mod no BeamNG e abre Android Auto USB/AOA. Sem ADB.",SS_LEFT,30,58,690,26,0);
  add_control(0,L"STATIC",L"Desktop Head Unit 2.x",SS_LEFT,30,98,300,24,0);
  g_path=add_control(WS_EX_CLIENTEDGE,L"EDIT",g_dhu,ES_AUTOHSCROLL|WS_TABSTOP,30,125,570,32,ID_DHU_PATH);
  add_control(0,L"BUTTON",L"Procurar...",BS_PUSHBUTTON|WS_TABSTOP,612,125,120,32,ID_BROWSE);
  add_control(0,L"STATIC",L"1. Conecte o cabo USB de dados     2. Copie o token     3. Abra a projecao",SS_LEFT,30,170,690,24,0);
  add_control(0,L"STATIC",L"Token de pareamento para RoadLink no BeamNG",SS_LEFT,30,205,400,22,0);
  g_token=add_control(WS_EX_CLIENTEDGE,L"EDIT",L"",ES_READONLY|ES_AUTOHSCROLL,30,232,570,34,ID_TOKEN);
  add_control(0,L"BUTTON",L"Copiar token",BS_PUSHBUTTON|WS_TABSTOP,612,232,120,34,ID_COPY);
  add_control(0,L"BUTTON",L"INSTALAR MOD + CONECTAR",BS_PUSHBUTTON|WS_TABSTOP,30,288,300,50,ID_CONNECT);
  add_control(0,L"BUTTON",L"Fechar DHU",BS_PUSHBUTTON|WS_TABSTOP,340,288,150,50,ID_STOP);
  add_control(0,L"STATIC",L"Sobreposicao sobre o jogo (posicao em pixels da tela)",SS_LEFT,30,355,690,24,0);
  add_control(0,L"STATIC",L"X",SS_LEFT,30,386,30,20,0); g_x=add_control(WS_EX_CLIENTEDGE,L"EDIT",L"",ES_NUMBER|WS_TABSTOP,30,408,72,30,ID_X);
  add_control(0,L"STATIC",L"Y",SS_LEFT,116,386,30,20,0); g_y=add_control(WS_EX_CLIENTEDGE,L"EDIT",L"",ES_NUMBER|WS_TABSTOP,116,408,72,30,ID_Y);
  add_control(0,L"STATIC",L"Largura",SS_LEFT,202,386,70,20,0); g_width=add_control(WS_EX_CLIENTEDGE,L"EDIT",L"",ES_NUMBER|WS_TABSTOP,202,408,82,30,ID_WIDTH);
  add_control(0,L"STATIC",L"Altura",SS_LEFT,298,386,70,20,0); g_height=add_control(WS_EX_CLIENTEDGE,L"EDIT",L"",ES_NUMBER|WS_TABSTOP,298,408,82,30,ID_HEIGHT);
  add_control(0,L"BUTTON",L"Sobrepor DHU no BeamNG",BS_PUSHBUTTON|WS_TABSTOP,395,405,240,36,ID_OVERLAY);
  g_status=add_control(0,L"STATIC",L"Pronto. Conecte o telefone e pressione Conectar Android Auto.",SS_LEFT,30,460,700,27,0);
  add_control(0,L"STATIC",L"A janela DHU fica sobre o jogo; use janela sem bordas e ajuste X/Y/tamanho para alinhar ao radio.",SS_LEFT,30,493,700,28,0);
  if (g_token) SetWindowTextA(g_token,g_token_value);
  { WCHAR b[32]; swprintf_s(b,32,L"%d",g_ox); SetWindowTextW(g_x,b); swprintf_s(b,32,L"%d",g_oy); SetWindowTextW(g_y,b); swprintf_s(b,32,L"%d",g_ow); SetWindowTextW(g_width,b); swprintf_s(b,32,L"%d",g_oh); SetWindowTextW(g_height,b); }
}

static LRESULT CALLBACK window_proc(HWND hwnd,UINT message,WPARAM wp,LPARAM lp) {
  switch (message) {
    case WM_CREATE: create_ui(hwnd); return 0;
    case WM_COMMAND:
      switch (LOWORD(wp)) {
        case ID_BROWSE: choose_dhu(); return 0;
        case ID_COPY: copy_token(); return 0;
        case ID_CONNECT: if (install_mod()) launch_dhu(); return 0;
        case ID_STOP:
          EnterCriticalSection(&g_lock); if (g_dhu_process) { TerminateProcess(g_dhu_process,0); CloseHandle(g_dhu_process); g_dhu_process=NULL; } LeaveCriticalSection(&g_lock);
          set_status(L"DHU fechado."); return 0;
        case ID_OVERLAY: place_overlay(); return 0;
      } break;
    case WM_DESTROY:
      save_config(); EnterCriticalSection(&g_lock); if (g_dhu_process) { TerminateProcess(g_dhu_process,0); CloseHandle(g_dhu_process); g_dhu_process=NULL; } LeaveCriticalSection(&g_lock);
      PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(hwnd,message,wp,lp);
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE previous,PWSTR command_line,int show) {
  WSADATA wsa; WNDCLASSW wc; HWND hwnd; MSG msg; HANDLE server_thread;
  (void)previous; (void)command_line; g_instance=instance;
  load_config();
  if (WSAStartup(MAKEWORD(2,2),&wsa)!=0) { MessageBoxW(NULL,L"Nao foi possivel iniciar a ponte USB.",APP_TITLE,MB_ICONERROR); return 1; }
  InitializeCriticalSection(&g_lock);
  ZeroMemory(&wc,sizeof(wc)); wc.lpfnWndProc=window_proc; wc.hInstance=instance; wc.lpszClassName=L"RoadLinkCompanionWindow"; wc.hCursor=LoadCursor(NULL,IDC_ARROW); wc.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);
  RegisterClassW(&wc);
  hwnd=CreateWindowExW(0,wc.lpszClassName,APP_TITLE,WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,780,580,NULL,NULL,instance,NULL);
  if (!hwnd) { WSACleanup(); DeleteCriticalSection(&g_lock); return 2; }
  server_thread=CreateThread(NULL,0,http_thread,NULL,0,NULL); if (server_thread) CloseHandle(server_thread);
  ShowWindow(hwnd,show); UpdateWindow(hwnd);
  while (GetMessageW(&msg,NULL,0,0)>0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
  WSACleanup(); DeleteCriticalSection(&g_lock); return (int)msg.wParam;
}
