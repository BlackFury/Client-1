#pragma warning( disable : 4291 )

#include "pch.h"
#include <windows.h>
#include "PowerDebug.h"
#include "Mouse.h"
#include "Bitmap.h"
#include "IDirectXDraw.h"
#include "mmsystem.h"
#include "SystemInfo.h"
#include <process.h>
#include "old.h"
#include <eh.h>
#include "ExpFltr.h"
#include <stdio.h>
#include "Comm.h"
#include "LocalString.h"
#include "App.h"
#include "Global.h"
#include "NewInterface/RootBoxUI.h"
#include "UIMouseEvent.h"
#include "SdlMouseInput.h"
#include "RenderBackend.h"
#include "DynamicViewGate.h"
#include <atomic>
#include "RenderLaunch.h"
#include "StaticSpriteOverlay.h"

extern Global g_Global;


inline int Abs(int x) {
	return ((x < 0) ? (-x) : (x));
}

QWORD FileTime2QWord(FILETIME *f);

extern int NBCURSOR;
extern CV2Sprite **lplpCursor;
extern Bitmap Grid;
extern char Force;

DWORD ThreadCTimeStamp = 0;

HANDLE hMouseThread = NULL;

UINT MouseDevice::QueryMouseEventID = NULL;
volatile LONG MouseDevice::DeviceCount = 0;
int MouseDevice::xPos = 0;
int MouseDevice::yPos = 0;
UINT MouseDevice::Buttons[4];
UINT MouseDevice::ButtonsState[4];
DWORD MouseDevice::Click[4];
int MouseDevice::xClick[4];
int MouseDevice::yClick[4];
DWORD MouseDevice::ButtonDown[4];
DWORD MouseDevice::LockEvent[4] = { DM_NONE, DM_NONE, DM_NONE, DM_NONE };
LPVOID MouseDevice::LockCustomPtr[4];
UINT (* MouseDevice::LockEventCallBack[4])(LPVOID);


//**************************************************************************************//
MouseDevice::MouseDevice( void )
//**************************************************************************************//
// Default Constructor
// 
{
   // Draw, menu and action threads can instantiate MouseDevice concurrently.
   // Only one query worker may consume the SDL input queue.
   if (InterlockedCompareExchange(&DeviceCount, 1, 0) == 0) {
      hMouseThread = (HANDLE)_beginthreadex(NULL, 0, QueryMouseEventThread, NULL,
          CREATE_SUSPENDED, &QueryMouseEventID);
      if (!hMouseThread || ResumeThread(hMouseThread) == static_cast<DWORD>(-1)) {
          if (hMouseThread) { CloseHandle(hMouseThread); hMouseThread = NULL; }
          InterlockedExchange(&DeviceCount, 0);
          g_App.Close("Could not start mouse input worker");
      }
   }
}

//*** Destructor ***********************************************************************//
MouseDevice::~MouseDevice( void )
//**************************************************************************************//
// Default Destructor
// 
{
//	DeviceCount--;
//	if (!DeviceCount) {}
}

void MouseDevice::SetPosition(int x, int y) {
   xPos = x;
	yPos = y;
}

bool MouseDevice::LockNextEvent(DWORD dwEvent, LPVOID lpCustomPtr, UINT (* CallBack)(LPVOID), int i) {
    // Refuse mouse event if the mouse is already locked.
    if( LockEvent[i] != DM_NONE ){
        return false;
    }
    
    LockEventCallBack[i] = CallBack;
    LockEvent[i] = dwEvent;
    LockCustomPtr[i] = lpCustomPtr;

    return true;
}

//**************************************************************************************//
void MouseDevice::GetPosition
//**************************************************************************************//
// Get the Mouse Cursor Position
// 
(
 int *x, // x Position of the Mouse Cursor
 int *y  // y Position of the Mouse Cursor
)
//**************************************************************************************//
{
   *x = xPos;
	*y = yPos;
}

//**************************************************************************************//
void MouseDevice::GetDrag
//**************************************************************************************//
// Get the Mouse Cursor Position
// 
(
 int *x, // x Position of the Mouse Cursor
 int *y, // y Position of the Mouse Cursor
 int Button
)
//**************************************************************************************//
{
	*x = xClick[Button];
	*y = yClick[Button];
}

//**************************************************************************************//
void MouseDevice::GetStatus
//**************************************************************************************//
// Get the Status of the Mouse
// 
(
 int *x, // x Position of the Mouse Cursor
 int *y, // y Position of the Mouse Cursor
 int *button // Button Status
)
//**************************************************************************************//
{
	*x = xPos;
	*y = yPos;
	for (int i = 0; i < 4; i++) {
		if (ButtonDown[i] && ButtonsState[i] != DM_NONE && ButtonsState[i] != DM_DRAG) {
         if (timeGetTime() - ButtonDown[i] > 250) {
				ButtonsState[i] = DM_DRAG;
         }
		}
		button[i] = ButtonsState[i];
		if (ButtonsState[i] != DM_DOWN && ButtonsState[i] != DM_DRAG)
			ButtonsState[i] = DM_NONE;
	
      if (LockEvent[i] == (unsigned)button[i] && LockEvent[i]) {
         LockEventCallBack[i](LockCustomPtr[i]);
         LockEvent[i] = DM_NONE;
         button[i] = DM_WAIT;
      }
   }

	if (GetSystemMetrics(SM_SWAPBUTTON)) {
		int Temp = button[0];
		button[0] = button[1];
		button[1] = Temp;
	}
}

//extern int Tabbing;//BLBLB 26 mars 2009 désactivé ce truc outdated.


extern BOOL inAttack;
static std::atomic<bool> cursorInViewport{true};

UINT WINAPI QueryMouseEventThread(LPVOID pParam) {
	g_App.StartThread(APP_MOUSE_THREAD);
	
   const bool inverseMouse = GetSystemMetrics(SM_SWAPBUTTON) != 0;
   BYTE buttonStatus[4] = {0,0,0,0};
   unsigned suppressedOutside = 0;
   long lastZButton = 0;
   t5c::render::TraceRenderLaunch("mouse-input", "SDL3 mouse worker active; no DirectInput mouse device");
   bool tracedSdlSample = false;

    DWORD lastDragTime = 0;

	do {
      ThreadCTimeStamp = 0;
         
      Sleep(5);
        	
      ThreadCTimeStamp = timeGetTime();
	  if (g_boQuitApp) break;
      // Coordinates and queued events must belong to one logical frame.
      std::unique_lock<std::mutex> viewInput(t5c::render::DynamicViewGate(),std::defer_lock);
      if (t5c::render::DynamicViewEnabled() && !viewInput.try_lock()) continue;
      t5c::platform::MouseSnapshot snapshot;
      if (!t5c::platform::MouseInput().Read(snapshot)) continue;
      if (!tracedSdlSample) {
          tracedSdlSample = true;
          t5c::render::TraceRenderLaunch("mouse-input", "SDL3 snapshot consumed by legacy movement/UI worker");
      }
      const HWND hwnd = siGethWnd();
      POINT point = {snapshot.x,snapshot.y};
      RECT client = {};
      int x=0,y=0;
      const bool valid = !IsIconic(hwnd) && ScreenToClient(hwnd,&point) && GetClientRect(hwnd,&client);
      const auto viewport = t5c::render::PresentOutputViewport(g_Global.GetDisplayW(),g_Global.GetDisplayH(),client.right,client.bottom);
      const bool inside = valid && t5c::render::MapOutputPoint(viewport,g_Global.GetDisplayW(),
          g_Global.GetDisplayH(),point.x,point.y,x,y);
      const bool InScreen = inside && snapshot.focused && !Custom.gWindowedSizing;
      cursorInViewport.store(inside,std::memory_order_relaxed);
      suppressedOutside &= snapshot.buttons;
      if (!InScreen) {
          // A press on a bar, title bar or during a move/resize must not
          // become a game click when the cursor later enters the viewport.
          unsigned alreadyDown=0;
          for (int i=0;i<4;++i)
              if (buttonStatus[i] || MouseDevice::Buttons[i]==DM_DOWN) alreadyDown|=1u<<i;
          suppressedOutside |= snapshot.buttons & ~alreadyDown;
          continue;
      }
      BYTE buttons[4] = {};
      for (int i = 0; i < 4; ++i)
          buttons[i] = ((snapshot.buttons & ~suppressedOutside) & (1u << i)) ? 0x80 : 0;
      const long wheelDelta = snapshot.wheel * 120;
        if (InScreen) {
            int i;
            MouseDevice::xPos = x < g_Global.GetScreenW() ? x : g_Global.GetScreenW()-1;
            MouseDevice::yPos = y < g_Global.GetScreenH() ? y : g_Global.GetScreenH()-1;

            RootBoxUI *rootBox = RootBoxUI::GetInstance();

            UIMouseEvent *mouse = UIMouseEvent::GetInstance();

            // If the state of the left button changed.
            if( buttonStatus[ 0 ] != buttons[ 0 ] ){
                // Mouse was pushed down.
                if( buttons[ 0 ] != 0 ){
                    LOG << "Left mouse down at " << MouseDevice::xPos << ", " << MouseDevice::yPos;
                    //boUIMouseControl = rootBox->LeftMouseDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    if( inverseMouse ){
                        mouse->QueueRightMouseDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }else{
                        mouse->QueueLeftMouseDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }
                }
                // Mouse was lifted up.
                else{
                    LOG << "Left mouse up at " << MouseDevice::xPos << ", " << MouseDevice::yPos;
                    //boUIMouseControl = rootBox->LeftMouseUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    if( inverseMouse ){
                        mouse->QueueRightMouseUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }else{
                        mouse->QueueLeftMouseUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }
                }

                buttonStatus[ 0 ] = buttons[ 0 ];
            }else

            // If the state of the left button changed.
            if( buttonStatus[ 1 ] != buttons[ 1 ] ){
                // Mouse was pushed down.
                if( buttons[ 1 ] != 0 ){
                    LOG << "Right mouse down at " << MouseDevice::xPos << ", " << MouseDevice::yPos;
                    //boUIMouseControl = rootBox->RightMouseDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    if( inverseMouse ){
                        mouse->QueueLeftMouseDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }else{
                        mouse->QueueRightMouseDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }
                }
                // Mouse was lifted up.
                else{
                    LOG << "Right mouse up at " << MouseDevice::xPos << ", " << MouseDevice::yPos;
                    //boUIMouseControl = rootBox->RightMouseUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    if( inverseMouse ){
                        mouse->QueueLeftMouseUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }else{
                        mouse->QueueRightMouseUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }
                }

                buttonStatus[ 1 ] = buttons[ 1 ];
            }else

            // If the state of the Z axis changed (Wheel change).
            if( wheelDelta != 0 ){

                LOG.Lock();
                LOG << "\r\nMouse wheel movement, pos: " << (int)wheelDelta << " prior pos: " << (int)lastZButton;
                LOG.Unlock();

                int delta = -wheelDelta / 120;//( lastZButton - wheelDelta ) / 120;
                
                // If wheel went up.
                if( delta > 0 ){
                    LOG.Lock();
                    LOG << "\r\nWheel up at " << MouseDevice::xPos << ", " << MouseDevice::yPos << " Delta = " << (int)delta << "  ";
                    LOG.Unlock();
                                       
                    long z;
                    for( z = 0; z < abs( delta ); z++ ){
                        //boUIMouseControl = rootBox->WheelUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                        mouse->QueueWheelUp( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }
                }else{
                    LOG.Lock();
                    LOG << "\r\nWheel down at " << MouseDevice::xPos << ", " << MouseDevice::yPos << " Delta = " << (int)delta << "  ";
                    LOG.Unlock();
                    long z;
                    for( z = 0; z < abs( delta ); z++ ){
                        //boUIMouseControl = rootBox->WheelDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                        mouse->QueueWheelDown( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    }
                }
                // Reset last Z button.
                lastZButton = wheelDelta;
                if(lastZButton > 0 )
                   g_Global.SetlastScrollStatus(1);
                else if(lastZButton < 0 )
                   g_Global.SetlastScrollStatus(-1);
            }else if( MouseDevice::ButtonsState[ 0 ] == DM_DRAG ){
                if( GetTickCount() >= lastDragTime ){
                    mouse->QueueDrag( MousePos( MouseDevice::xPos, MouseDevice::yPos ) );
                    lastDragTime = GetTickCount() + 50; // ms
                }
            }

            for ( i = 0; i < 4; i++) {
			    if (buttons[i]) {
                if (MouseDevice::Buttons[i] == DM_UP) {
                   MouseDevice::xClick[i] = MouseDevice::xPos;
                   MouseDevice::yClick[i] = MouseDevice::yPos;
                   MouseDevice::Buttons[i] = DM_DOWN;
                   if (!MouseDevice::LockEvent[i] || (MouseDevice::LockEvent[i] == DM_DOWN)) {
                      MouseDevice::ButtonsState[i] = DM_DOWN;
                   }
				       MouseDevice::ButtonDown[i] = timeGetTime();
                } else if (MouseDevice::Buttons[i] != DM_WAIT || MouseDevice::ButtonsState[i] != DM_DRAG) {
                   if (Abs(MouseDevice::xClick[i] - MouseDevice::xPos) > 25 || Abs(MouseDevice::yClick[i] - MouseDevice::yPos) > 25)
                      if (!MouseDevice::LockEvent[i] || (MouseDevice::LockEvent[i] == DM_DRAG)) {
                         MouseDevice::ButtonsState[i] = DM_DRAG;
                      }
                }
			    } else {
                if (MouseDevice::Buttons[i] == DM_DOWN || MouseDevice::ButtonsState[i] == DM_DRAG) {
					    if (timeGetTime() - MouseDevice::Click[i] < 250) {
						    MouseDevice::ButtonsState[i] = DM_DOUBLE_CLICK;
						    MouseDevice::Click[i] = 0;
					    } else if (MouseDevice::ButtonsState[i] == DM_DRAG) {
						    MouseDevice::ButtonsState[i] = DM_DROP;
						    MouseDevice::Click[i] = timeGetTime();
					    } else {
                      MouseDevice::ButtonsState[i] = DM_CLICK;
						    MouseDevice::Click[i] = timeGetTime();
					    }
				    }
				    MouseDevice::ButtonDown[i] = 0;
				    MouseDevice::Buttons[i] = DM_UP;
				    if (!i)
					    inAttack = FALSE;
			    }
		    }
		}
   } while (!g_boQuitApp);


	g_App.ExitThread(APP_MOUSE_THREAD);
	_endthreadex(1);
   return 1;
}

CMouseCursor::CMouseCursor(void) {
   InitializeCriticalSection(&csInternal);
   vsfCursor = NULL;
   iXCor = 0;
   iYCor = 0;
}

CMouseCursor::~CMouseCursor(void) {
   DeleteCriticalSection(&csInternal);
}

CMouseCursor *CMouseCursor::GetInstance(void) {
   static CMouseCursor mcDevice;
   return &mcDevice;
}

void CMouseCursor::SetCustomCursor(CV2Sprite *cc, int x, int y, bool corr ) {
   EnterCriticalSection(&csInternal);
   vsfCursor = cc;
   iXCor = x;
   iYCor = y; 
   correction = corr;
   LeaveCriticalSection(&csInternal);
}

void CMouseCursor::DrawCursor(int x, int y, t5c::render::StaticSpriteBatch* overlay) {
    if (!cursorInViewport.load(std::memory_order_relaxed)) return;
    EnterCriticalSection(&csInternal);
    int xPos = x;
    int yPos = y;
    int CursorWidth = 40;
    int CursorHeight = 47;
    int xGridPixel = 32;
    int yGridPixel = 16;

    V2SPRITEFX fx;
    ZeroMemory(&fx, sizeof(V2SPRITEFX));
    RECT r = {0, 0, g_Global.GetScreenW(), g_Global.GetScreenH()};
    fx.lpClipRect = &r;
    // The cursor is the final game-frame sprite. Only known static array
    // entries are eligible; animations and custom drag cursors stay on CPU.
    const auto drawCursorSprite = [&](int index) {
        CV2Sprite* sprite = lplpCursor[index];
        const bool isStatic = index >= 0 && index < 16 && index != 1 && index != 2;
        if (overlay && isStatic && overlay->Capture(sprite, x+iXCor, y+iYCor, r, false, index == 0 && !Force && !vsfCursor)) return;
        if (overlay) overlay->FlushCpu(lpDXDirectDraw->GetBackBufferDirect());
        sprite->DrawSpriteN(x+iXCor, y+iYCor, &fx);
    };
    if( !correction )
    {
        //fx.dwFX |= FX_NOCORRECTION;
    }

    // If a forced cursor or a custom cursor was specified.
    if (Force || vsfCursor) 
    {
        int dwMouseDistance = g_Global.GetScreenWDiv2()*3;    
        // Determine the exact forced cursor to use.
        if (Force != 9+NBCURSOR && !vsfCursor) 
        {
            int a = xPos*3;
            int b = yPos*4;
            if (b > dwMouseDistance) 
            {
                if (a > dwMouseDistance) 
                {
                    a -= dwMouseDistance;
                    b -= dwMouseDistance;
                    if (a > b*2)
                        Force = 3+NBCURSOR;
                    else if (b > a*2)
                        Force = 5+NBCURSOR;
                    else
                        Force = 4+NBCURSOR;	
                } 
                else 
                {
                    b -= dwMouseDistance;
                    a = dwMouseDistance - a;
                    if (a > b*2)
                        Force = 7+NBCURSOR;
                    else if (b > a*2)
                        Force = 5+NBCURSOR;
                    else
                        Force = 6+NBCURSOR;
                }
            } 
            else 
            {
                if (a > dwMouseDistance) 
                {
                    a -= dwMouseDistance;
                    b = dwMouseDistance - b;
                    if (a > b*2)
                        Force = 3+NBCURSOR;
                    else if (b > a*2)
                        Force = 1+NBCURSOR;
                    else
                        Force = 2+NBCURSOR;
                } else 
                {
                    a = dwMouseDistance - a;
                    b = dwMouseDistance - b;
                    if (a > b*2)
                        Force = 7+NBCURSOR;
                    else if (b > a*2)
                        Force = 1+NBCURSOR;
                    else
                        Force = 8+NBCURSOR;
                }			
            }
        }
        
        
        // Display either the custom vsf cursor or the forced cursor.
        if (vsfCursor) 
        {
            if (overlay) overlay->FlushCpu(lpDXDirectDraw->GetBackBufferDirect());
            vsfCursor->DrawSpriteN(x+iXCor, y+iYCor, &fx);
        } 
        else 
        {
            drawCursorSprite(Force);
        }
        LeaveCriticalSection(&csInternal);
        return;
    } 
    else 
    {
        // Release the cursor looking for the new UI ownership.
        LeaveCriticalSection(&csInternal);
		bool mouseOwned  = RootBoxUI::GetInstance()->IsMouseOwned(MousePos(x, y));
        EnterCriticalSection(&csInternal);

        if( mouseOwned )
        {
            // Only draw the hand icon when in the new interface
            drawCursorSprite(0);            
        }
        else
        {
           //++NMNMNM [ZOOM mode Correction]
           int dwZoomStatus = g_Global.GetZoomStatus();
           if(dwZoomStatus)
           {
              int dwNewWidth  =   g_Global.GetScreenW()- (g_Global.GetScreenW()*(5*dwZoomStatus)/100);
              int dwNewHeight =   g_Global.GetScreenH()- (g_Global.GetScreenH()*(5*dwZoomStatus)/100);
              int dwNX = (xPos * dwNewWidth ) / g_Global.GetScreenW();
              int dwNY = (yPos * dwNewHeight) / g_Global.GetScreenH();
              xPos = dwNX + ((g_Global.GetScreenW()-dwNewWidth)/2);
              yPos = dwNY + ((g_Global.GetScreenH()-dwNewHeight)/2);
           }

            // Otherwise check what type of unit is at the mouse position
            // (grid coordinates) and show the associated cursor.
            if (Grid(((xPos+48-16)/xGridPixel),(yPos-8)/yGridPixel)) 
            {
               int dwType = Grid(((xPos+48-16)/xGridPixel),(yPos-8)/yGridPixel); 
               if(dwType == 2 && !Player.rangedAttack)
                  dwType--;
               else if(dwType ==3) //item
                  dwType = 17;     // Bulle pour parler...
               else if(dwType ==4) //Door / coffre
                  dwType = 16;     // Door Cursor
               else if(dwType ==5) //item
                  dwType = 16;     // take item cursor...
               drawCursorSprite(dwType);
               /*
               char strtoto[1000];
               sprintf(strtoto,"[33]Cursor Index == [%d][dwType]\n",Grid(((xPos+48-16)/xGridPixel),(yPos-8)/yGridPixel));
               OutputDebugString(strtoto);
               */
            } 
            else 
            {
               /*
                char strtoto[1000];
                sprintf(strtoto,"[44]Cursor Index == [%d]\n",Grid(((xPos+48-16)/xGridPixel),(yPos-8)/yGridPixel));
                OutputDebugString(strtoto);
                */
                drawCursorSprite(Grid(((xPos+48-16)/xGridPixel),(yPos-8)/yGridPixel));
            }
        }
    }

    LeaveCriticalSection(&csInternal);
   return;
}
