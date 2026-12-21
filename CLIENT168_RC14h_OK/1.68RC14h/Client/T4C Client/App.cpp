#include "pch.h"
// Include 
#include "App.h"
#include "TFCPacket.h" // vector.
#include "COMM.h"
#include "IDirectXDraw.h"
#include "ZoneDiagnostics.h"
#include "ShutdownLifecycle.h"
#include "PowerDebug.h"
#include "Fading.h"
#include "GameMusic.h"
#include "V2Database.h"
#include "Disp.h"
#include "LocalString.h"
#include "GUILocalString.h"   
#include "GUIDELocalString.h" // steph ajout
#include "NewInterface/RootBoxUI.h"
#include "NewFont.h"
#include "Lock.h"

#include "Global.h"
#include "SaveGame.h"

// Extern Global.
extern Font *fFont;
extern Font *fSystemFont;
extern Font *fSkillFont;
extern Font *fSkillFont2;
extern Font *fNewGuiFont;
extern Font *fNewGuiBtnFont;
extern Font *fNewGuiBtnFontBig;
extern Font *fNewGuiBtnFont2;
extern Font *fNewGuiBtnFont3;
extern Font *fNewGuiInfoFont;
extern Font *fNewGuiInfoFont2;
extern Font *fNewGuiSpellFont;
extern Font *fMenuFont;
extern Font *fMenuLittleFont;
extern Font *fMenuDescFont;
extern Font *BucephalusFont;
extern CV2Sprite **lplpCursor;
extern HANDLE InterPacketEvent;
extern char *MsgDay;
extern HANDLE hMaintenanceThread;
extern HANDLE hDrawThread;
extern HANDLE hMouseActionThread;
extern HANDLE hMouseThread;
extern CSaveGame g_SaveGame;

// Global Var.
AppManagement g_App;
AppVariable   g_Var;
bool          g_boQuitApp = false;
bool          g_UiInit = false;
bool          g_boWaitForShutdown = true;
EVENTHELP	  g_EventHelp;

unsigned char *g_ListData  = NULL;
int            g_ListSize  = 0;

static CLock  drawLock;
static CLock  mainLock;
static CLock  mouseLock;
static CLock  packetLock;

static bool loading = false;

//*********************************************************************************
AppManagement::AppManagement( void )
/**********************************************************************************
 * AppManager Constructor
 */
{
   // Constructor
   SMT_Exit = true;
   SCT_Exit = true;
   DT_Exit  = true;
   MT_Exit  = true;
   MS_Exit  = true;
   CD_Exit  = true;
   
   boFocus   = true;
   AddFontResource("t4cbeaulieuxv2.ttf"); // steph Fonts\\ retiré
}

//*********************************************************************************
AppManagement::~AppManagement( void )
/**********************************************************************************
 * App Manager Desctructor
 */
{

   
}

static void TraceCloseStage(const char* stage) {
    char message[192] = {};
    sprintf_s(message, sizeof(message), "tid=%lu %s",
        static_cast<unsigned long>(GetCurrentThreadId()), stage ? stage : "(none)");
    t5c::diagnostics::Trace("shutdown", message);
}
#define CLOSELOG(str) do { TraceCloseStage(str); if (Custom.Debug) { FILE* f = fopen("exit.log", "ab"); if (f) { fprintf(f, "\r\n%s", (str) ? (str) : "(none)"); fclose(f); } if (str) OutputDebugString(str); } } while (0);

//////////////////////////////////////////////////////////////////////////////////////////
UINT AppManagement::AsyncClose
//////////////////////////////////////////////////////////////////////////////////////////
//  Asynchronous closing function
// 
(
 LPVOID theApp // Unused
)
//////////////////////////////////////////////////////////////////////////////////////////
{
    AppManagement *app = static_cast< AppManagement * >( theApp );

    CLOSELOG( "OUT-1" );
    // Are we in quitting mode ? No then...
    int i; // Loop value
    bool cleanupOk = true;
  
  
    // Set the flag that we are currenlty closing the application.    

    try
    {
       Sleep(250);
      // Sending the Close packet (20) to the Server.
      TFCPacket Send;
      Send << (short)20;//BLBLBL déconnexion finale
  
      if (COMM.Ctr) {
         // Was socket created ?
         SEND_PACKET(Send);
         Sleep(50);
      }

      if( g_UiInit ){
        // Notify all UI of a shutdown.
        RootBoxUI::GetInstance()->ClientShutdown();
      }

      CLOSELOG( "OUT1" );
   
      if( siGetMainWndHook() != 0 ){
          UnhookWindowsHookEx( siGetMainWndHook() );
      }
  
      CLOSELOG( "OUT2" );

	  // Allow time for the close packet to be sent.
	  Sleep( 1000 );
	  CLOSELOG( "OUT2.1" );
      // Close the COMM Center
      COMM.Close();

      CLOSELOG( "OUT4" );
  
      // Never suspend a worker and then free a font, surface or mutex it
      // might still own. Wait for the real thread handles to be signaled.
      CLOSELOG("waiting for drawing, maintenance and mouse workers");
      if (!t5c::platform::WaitForGameWorker(hDrawThread, 5000) ||
          !t5c::platform::WaitForGameWorker(hMaintenanceThread, 5000) ||
          !t5c::platform::WaitForGameWorker(hMouseThread, 5000) ||
          !t5c::platform::WaitForGameWorker(hMouseActionThread, 5000)) {
          CLOSELOG("game worker failed to exit; skipping destructive cleanup");
          t5c::platform::Shutdown().Complete(false);
          return 1;
      }
      CLOSELOG("drawing, maintenance and mouse workers exited");
      // Keep the historical bounded wait for the other worker exit flags.
      for (i = 0; i < 200 && !(app->SMT_Exit && app->SCT_Exit && app->CD_Exit); ++i)
          Sleep(15);
      if (!(app->SMT_Exit && app->SCT_Exit && app->CD_Exit)) {
          CLOSELOG("sound/CD worker failed to exit; skipping destructive cleanup");
          t5c::platform::Shutdown().Complete(false);
          return 1;
      }
      CLOSELOG("release FontManager after worker exit");
      FontManager::GetInstance()->Release();

      CLOSELOG( "OUT6" );
  
      try{
      // Music Section. We are currently Stopping and closing the CDAudio
      g_GameMusic.Stop();
      //CloseCDAudio();
      if (ug_T3SoundManager) {
         if (ug_T3SoundManager->hEvent)
            SetEvent(ug_T3SoundManager->hEvent);
         Sleep(50);
         if (ug_T3SoundManager)
            delete ug_T3SoundManager;
         ug_T3SoundManager = NULL;
         
      }
      }catch(...){
          LOG << "\r\nError closing sound.";
      }
	
	  CLOSELOG( "OUT6.1" );

      // The native renderer owns no exclusive mode or palette fade.
      if (lpDXDirectDraw) {
         CLOSELOG( "OUT6.6" );
         lpDXDirectDraw->Release();
         CLOSELOG( "OUT6.7" );
         delete lpDXDirectDraw;
         lpDXDirectDraw = NULL;
      }

      // Delete Mouse Cursor
      delete [] lplpCursor;
  
      // Restore Mouse Cursor
      int h = ShowCursor(true);
      while (!h) {
         h = ShowCursor(true);
      }

      CLOSELOG( "OUT7" );
  
      // Delete InterpretPacket Event.
      if (InterPacketEvent) {
         CloseHandle(InterPacketEvent);
         InterPacketEvent = NULL;
      }
  
      CLOSELOG( "OUT8" );
       

      // Delete font handler and all fonts
      if (UniqueFontHandler)
         delete UniqueFontHandler;

      CLOSELOG( "OUT8.1" );
      if (fFont)
         delete fFont;
      CLOSELOG( "OUT8.2" );
      if (fSkillFont)
         delete fSkillFont;
      if (fSkillFont2)
         delete fSkillFont2;
      CLOSELOG( "OUT8.3" );
      if (BucephalusFont)
         delete BucephalusFont;
      CLOSELOG( "OUT8.4" );
      if (fMenuFont)
         delete fMenuFont;
      CLOSELOG( "OUT8.5" );
      if (fMenuLittleFont)
         delete fMenuLittleFont;
      CLOSELOG( "OUT8.6" );
      if (fMenuDescFont)
         delete fMenuDescFont;
      CLOSELOG( "OUT8.7" );
      if (fSystemFont)
         delete fSystemFont;
      CLOSELOG( "OUT8.8" );
      if (fNewGuiFont)
         delete fNewGuiFont;
      CLOSELOG( "OUT8.9" );
      if (fNewGuiBtnFont)
         delete fNewGuiBtnFont;
      if (fNewGuiBtnFontBig)
         delete fNewGuiBtnFontBig;
      if (fNewGuiBtnFont2)
         delete fNewGuiBtnFont2;
      if (fNewGuiBtnFont3)
         delete fNewGuiBtnFont3;
      CLOSELOG( "OUT8.10" );
      if (fNewGuiSpellFont)
         delete fNewGuiSpellFont;
      CLOSELOG( "OUT8.11" );
      if (fNewGuiInfoFont)
         delete fNewGuiInfoFont;
      if (fNewGuiInfoFont2)
         delete fNewGuiInfoFont2;



      CLOSELOG( "OUT9" );
      
	  // If there is a Message of the Day, delete it!
      if (MsgDay)
         delete MsgDay;
    }catch( ... ){
        cleanupOk = false;
        CLOSELOG( "ERROR QUITTING APP." );
    }

    try{
		CLOSELOG( "OUT9.2" );
		//ShowWindow( siGethWnd(), SW_HIDE );        

        CLOSELOG( "OUT10" );
        // Display the Custom Error Message
        switch (app->dwErrNb) {
		case 1: {
         MessageBox(NULL, app->lpszErrStr, g_LocalString[410], MB_OK | MB_TOPMOST );
              } break;
        }

    }catch(...){
    }

    CLOSELOG( "OUT11" );

    // Delete all local String.
    g_LocalString   .Release();
    g_GUILocalString.Release();
	g_GUIDELocalString.Release(); // steph ajout

    if(g_ListData)
       delete []g_ListData;
    g_ListData = NULL;
    

    // Do not fcloseall() while the window thread is still alive. The CRT
    // closes remaining streams when WinMain returns.
   
    CLOSELOG( "OUT12" );

	// New delete
    g_V2Database.Release();

    g_boWaitForShutdown = false;
    CLOSELOG("worker cleanup complete");
    t5c::platform::Shutdown().Complete(cleanupOk);
    return cleanupOk ? 0 : 1;
}

//*********************************************************************************
void AppManagement::Close( char *szReason )
/**********************************************************************************
 * Close the application.
 *
 * @REMARK This function should always be call in order to terminate the 
 * application and make the proper clean up.
 */
{
    // Close Application       
    if (!g_boQuitApp && t5c::platform::Shutdown().Begin()) {
        t5c::diagnostics::StopWatchdog();
        t5c::diagnostics::Trace("shutdown", szReason ? szReason : "close requested");
		CLOSELOG( "-----" );
		CLOSELOG( szReason );

		LOG << "* CLS = " << szReason << "\r\n";
        g_boQuitApp = true;
        unsigned int nil;
        HANDLE hCloseThread = (HANDLE)_beginthreadex( NULL, 0, AsyncClose, this, CREATE_SUSPENDED, &nil );

		if( hCloseThread == NULL ){
            CLOSELOG("cannot create cleanup worker");
            t5c::platform::Shutdown().Complete(false);
		}else{
            t5c::platform::Shutdown().SetWorker(hCloseThread);
            if (ResumeThread(hCloseThread) == static_cast<DWORD>(-1)) {
                CLOSELOG("cannot start cleanup worker");
                t5c::platform::Shutdown().Complete(false);
            }
		}
		// Wait 30 seconds for the object to close.
		/*if( WaitForSingleObject( hCloseThread, 30000 ) == WAIT_TIMEOUT ){
			exit( -1235 );
		}*/
    }
}

//*********************************************************************************
void AppManagement::SetError
/**********************************************************************************
 * This function Set andError Number and an Error String to be displayed by the 
 * Close Method.
 */
(
 DWORD dwErr,    // Error Number
 char *lpszErr   // Error String
)
//*********************************************************************************
{
   if (!g_boQuitApp) {
		// Set Error # and Message.
		dwErrNb = dwErr;
		lpszErrStr = new char [strlen(lpszErr)+1];
		strcpy(lpszErrStr, lpszErr);
   }
}

//*********************************************************************************
void AppManagement::ExitThread
/**********************************************************************************
 * This method notify the Application Managr than a Core Thread has terminated. 
 * It is not currently supported to add custom thread to this method.
 */
(
 DWORD dwThread  // Internal Thread ID (Not the Window Thread ID)
)
//*********************************************************************************
{
   // Set the Flag to Exit Thread
   switch (dwThread) {
   case APP_MOUSE_THREAD:			MS_Exit  = true;	break;
   case APP_CD_THREAD:				CD_Exit  = true;	break;
   case APP_DRAWING_THREAD:		DT_Exit  = true;	break;
   case APP_MAINTENANCE_THREAD:	MT_Exit  = true;	break;
   case APP_SOUND_THREAD:			SMT_Exit = true;	break;
   case APP_VOLUME_THREAD:			SCT_Exit = true;	break;
      
   default:					  
      SetError(1, g_LocalString[393]); 
      Close(g_LocalString[393]); 
      break;
   }
}

//*********************************************************************************
void AppManagement::StartThread
/**********************************************************************************
 * This method notify the Application manager that a Core Thread has started. 
 * It is not currently supported to add custom thread to this method.
 */
(
 DWORD dwThread  // Internal Thread ID (Not the Window Thread ID)
)
//*********************************************************************************
{
   // Set the Flag to Start Thread
   switch (dwThread) {
   case APP_MOUSE_THREAD:			MS_Exit  = false;	break;
   case APP_CD_THREAD:				CD_Exit  = false;	break;
   case APP_DRAWING_THREAD:		DT_Exit  = false;	break;
   case APP_MAINTENANCE_THREAD:	MT_Exit  = false;	break;
   case APP_SOUND_THREAD:			SMT_Exit = false;	break;
   case APP_VOLUME_THREAD:			SCT_Exit = false;	break;
      
   default:					  
      SetError(1, g_LocalString[394]); 
      Close(g_LocalString[394]); 
      break;
   }
}

//*********************************************************************************
bool AppManagement::isFocus( void )
/**********************************************************************************
 * This method return the application focus state (set by the SetFocus method). 
 *
 * @RETURN <b>true</b> if the application has the focus, <b>false</b> if the 
 * application hasn't the focus.
 */
{
   // is the App on Focus ?
   return boFocus;
}

//*********************************************************************************
void AppManagement::SetFocus
/**********************************************************************************
 * This method tell the application manager if the application has the focus.
 */
(
 bool b          // Focus State
)
//*********************************************************************************
{
    
    //if( !loading ){//BLBLBL 26 mars 2009 tentative de toujours lock/unlock les threads quand on arrive en focus
        // Lock all principal threads.
        /*LOG << "\r\nLocking DrawThread.";
        LockDrawThread();    
        LOG << "\r\nLocking MainThread.";
        LockMainThread();    
        LOG << "\r\nLocking MouseThread.";
        LockMouseThread();
        LOG << "\r\nLocking PacketThread.";
        LockPacketThread();*/
    /*}else{
        LOG << "\r\nloading is TRUE";
    }*/

    if( b ){
        LOG << "\r\nSetting focus to true.";
    }else{
        LOG << "\r\nSetting focus to false.";
    }
  
    
    // Set the app Focus.
//    boFocus = b; //BLBLBL freeze test
//      boFocus= true;

    //if( !loading ){
        LOG << "\r\nUnLocking All.";
        // Release all principal threads.
     /*   UnlockDrawThread();
        UnlockMainThread();
        UnlockMouseThread();
        UnlockPacketThread();*/
    //}
	/*else if( b ){//BLBLBL  : 26 mars 2009 tentative de virer ça
      // If focus was set, reload the load.pcx image.
        IDirectXImage diLoading;

        try {
            // Load.PCX for 800 and 1024
            char strLOADName[20];
            sprintf(strLOADName,"LOAD%d.PCX",g_Global.GetScreenW());
            if (diLoading.LoadImage(strLOADName,g_Global.GetScreenW(),g_Global.GetScreenH())) 
            {
                DXDClear();
                DXDBlt(diLoading);
                DXDFlip();
                LOG << "* END = 0-2-a\r\n";
            }
        } catch (...) {
            LOG << "* WRN = LOAD.PCX\r\n";
        };
    }*/
}

//*********************************************************************************
AppVariable::AppVariable( void )
/**********************************************************************************
 * Constructor. Initialize global application variable to default state.
 */
{
   inGame           = false; 
   InvalideSaveGame = false;
   bMemory          = false; 
   minimizeState    = false;
   //tWaitFPSTime     = 1000/17; // steph désactivation
}

void AppManagement::LockDrawThread(){     drawLock.Lock(); }
void AppManagement::UnlockDrawThread(){   drawLock.Unlock(); }
void AppManagement::LockMainThread(){     mainLock.Lock(); }
void AppManagement::UnlockMainThread(){   mainLock.Unlock(); }
void AppManagement::LockMouseThread(){    mouseLock.Lock(); }
void AppManagement::UnlockMouseThread(){  mouseLock.Unlock(); }
void AppManagement::LockPacketThread(){   packetLock.Lock(); }
void AppManagement::UnlockPacketThread(){ packetLock.Unlock(); }

//////////////////////////////////////////////////////////////////////////////////////////
void AppManagement::SetLoading
//////////////////////////////////////////////////////////////////////////////////////////
// 
// 
(
 bool loadValue
)
//////////////////////////////////////////////////////////////////////////////////////////
{
    if( loadValue ){
        LOG << "\r\nSetting loading value to true.";
    }else{
        LOG << "\r\nSetting loading value to false.";
    }
    loading = loadValue;
}

bool AppManagement::IsLoading(){ return loading; };