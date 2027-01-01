#include "pch.h"
#include <windows.h>
#include "RustSpriteBlend.h"
#include "WorldCapture.h"
#pragma warning( disable: 4786 )
#include "Sprite.h"
#include "Warningbox.h"
#include "PowerDebug.h"
#include "V2Database.h"
#include "MacroHandler.h"
#include "App.h"
#include "Global.h"
#include "V2PalManager.h"
#include "MemMapFile.h"
#include "SaveGame.h"
#include "RustZlib.h"
extern CSaveGame g_SaveGame;

int MEMORY1 = 0;

// Function Member
Sprite::Sprite(void) {
// Constructeur
	lpSpriteSurface = NULL;
	lpSpriteEntry = NULL;
   Dither = FALSE;
   lpSpritePal = NULL;
   lpRefPal = NULL;
}

Sprite::~Sprite(void) {
// Destructeur
   Release();
	if (lpSpriteEntry)
		delete lpSpriteEntry;
   if (lpSpritePal)
      delete lpSpritePal;
}

void Sprite::Release(void) {
// Release Memory
   if (lpSpriteSurface && !g_boQuitApp) {
		lpSpriteSurface->Release(); // Ligne Succeptible de causer de serieux bug
		lpSpriteSurface = NULL;
	}

   MEMORY1 -= Width*Height;
}

LPWORD Sprite::GetSurfaceMemory(VOID) {
   DDSURFACEDESC ddsd;
   ZeroMemory(&ddsd, sizeof(ddsd));
   ddsd.dwSize = sizeof(ddsd);

   lpSpriteSurface->Lock(NULL, &ddsd, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL);

   return (LPWORD)(ddsd.lpSurface);
}

void Sprite::ReleaseSurfaceMemory(LPWORD lpb) {
   lpSpriteSurface->Unlock((LPBYTE)lpb);
}

void Sprite::Create(int W, int H, BOOL f, int Color, int Xc, int Yc, int XFc, int YFc) {
   DDSURFACEDESC Sprite;
	LPDDCOLORKEY lpddColorKey;

	Width = W;
	Height = H;
   MEMORY1 += Width*Height;

	fTransparent = f;
   TransColor = Color;
	xCor = Xc;
	yCor = Yc;
	FlipxCor = XFc;
	FlipyCor = YFc;

	SpriteRect.left            = 0;
	SpriteRect.top             = 0;
   SpriteRect.right           = Width;
	SpriteRect.bottom          = Height;

   ZeroMemory(&Sprite, sizeof(Sprite));
   Sprite.dwSize            = sizeof(Sprite);
   Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
	Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
   Sprite.dwHeight          = Height;
	Sprite.dwWidth           = Width;
   
   //LOG << "Create Sprite: Width = " << Width << ", Height = " << Height << "\r\n";
   //LOG << "INFO = " << (int)lpDXDirectDraw << ", " << (int)lpDXDirectDraw->lpdd << ", " << (int)lpSpriteSurface << "\r\n";

   try {
   DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpSpriteSurface, NULL), "Create Sprite");
   } catch (...) {
      LOG << "* ILLEGAL CALL TO CREATE SURFACE, TRYING AGAIN\r\n";
/*      Sleep(50);
      ZeroMemory(&Sprite, sizeof(Sprite));
      Sprite.dwSize            = sizeof(Sprite);
      Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
	   Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
      Sprite.dwHeight          = Height;
	   Sprite.dwWidth           = Width+13;
      DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpSpriteSurface, NULL), "Create Sprite");
*/   
   exit(0);
   }

	lpddColorKey = new DDCOLORKEY;
   lpddColorKey->dwColorSpaceHighValue = TransColor;
   lpddColorKey->dwColorSpaceLowValue  = TransColor;
	
   DXDErrorHandle(lpSpriteSurface->SetColorKey(DDCKEY_SRCBLT, lpddColorKey), "Create Sprite 2");

	delete lpddColorKey;

	DDSURFACEDESC Sprite2;
	memset(&Sprite2, 0, sizeof(Sprite2));
	Sprite2.dwSize = sizeof(Sprite2);	
   DXDErrorHandle(lpSpriteSurface->Lock(NULL, &Sprite2, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL), "Draw Overlap");

   for (int i = 0; i < Sprite2.lPitch*Height/2; i++)
      ((LPWORD)Sprite2.lpSurface)[i] = (WORD)TransColor;
	lpSpriteSurface->Unlock(Sprite2.lpSurface);
}
	
struct V2Sprite_sprite_header
{		
   unsigned short	dwCompType;	 // 1=unpack 2=pack 9 =Zip
   unsigned short	flag1;		 
   unsigned short	dwWidth;		 
   unsigned short	dwHeight; 	 
   short			   shOffX1;		 
   short			   shOffY1;		 
   short			   shOffX2;		 
   short			   shOffY2;		 
   unsigned short	ushTransparency;
   unsigned short	ushTransColor;	// Index de la couleur transparente
   unsigned long	dwDataUnpack;
   unsigned long	dwDataPack;
};

void Sprite::LoadSprite(char *ID) 
{
// Load a Sprite rom a SpriteID
	// Initialisation de Variable.
	DDSURFACEDESC Sprite;
	LPDDCOLORKEY lpddColorKey;

   signed long offset;
   char database;
	
   g_V2Database.GetOffsetAndDB(ID, offset, database);
   
   V2Sprite_sprite_header Junk;

   g_V2Database.m_pDataBuffer[database].CpyMemory(&Junk,sizeof(Junk),offset);
   Junk.dwCompType      ^= 0xAAAA;
   Junk.flag1           ^= 0x1458;
   Junk.dwWidth         ^= 0x1234;
   Junk.dwHeight        ^= 0x6242;
   Junk.shOffX1         ^= 0x2355;
   Junk.shOffY1         ^= 0xF6C3;
   Junk.shOffX2         ^= 0xAAF3;
   Junk.shOffY2         ^= 0xAAAA;
   Junk.ushTransparency ^= 0x4321;
   Junk.ushTransColor   ^= 0x1234;
   Junk.dwDataUnpack    ^= 0xDDCCBBAA;
   Junk.dwDataPack      ^= 0xAABBCCDD;
   
   int dwOffsetData = offset+sizeof(V2Sprite_sprite_header);
   
   
   // Read Header
   Width = Junk.dwWidth;
   Height = Junk.dwHeight;

   MEMORY1 += Width*Height;

   xCor = Junk.shOffX1;
   yCor = Junk.shOffY1;
   FlipxCor = Junk.shOffX2;
   FlipyCor = Junk.shOffY2;
   fTransparent = Junk.ushTransparency;
   TransColor = Junk.ushTransColor;
   WORD wPal, wRed, wGreen, wBlue, wColor;
   if (CV2PalManager::GetInstance()->m_plRefPal.GetPalette() == nullptr) // DaP ajout
	   CV2PalManager::GetInstance()->m_plRefPal.LoadPalette("Bright1"); // DaP ajout
   LPBYTE lpPal = CV2PalManager::GetInstance()->GetPal("", 1);
   wRed = (lpPal[(TransColor*3)])>>lpDXDirectDraw->bRDown;
   wGreen = (lpPal[(TransColor*3)+1])>>lpDXDirectDraw->bGDown;
   wBlue = (lpPal[(TransColor*3)+2])>>lpDXDirectDraw->bBDown;
   wColor = (wRed<<lpDXDirectDraw->bRUp)+(wGreen<<lpDXDirectDraw->bGUp)+(wBlue<<lpDXDirectDraw->bBUp);
   TransColor = wColor;

   SpriteRect.left            = 0;
	SpriteRect.top             = 0;
   SpriteRect.right           = Width;
	SpriteRect.bottom          = Height;

   ZeroMemory(&Sprite, sizeof(Sprite));
	Sprite.dwSize            = sizeof(Sprite);
   Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
	Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
   Sprite.dwHeight          = Height;
	Sprite.dwWidth           = Width;

	DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpSpriteSurface, NULL), "Load Sprite");

	lpddColorKey = new DDCOLORKEY;
   lpddColorKey->dwColorSpaceHighValue = TransColor;
   lpddColorKey->dwColorSpaceLowValue = TransColor;
	
	DXDErrorHandle(lpSpriteSurface->SetColorKey(DDCKEY_SRCBLT, lpddColorKey), "Load Sprite 2");

	memset(&Sprite, 0, sizeof(Sprite));
	Sprite.dwSize = sizeof(Sprite);
	DXDErrorHandle(lpSpriteSurface->Lock(NULL, &Sprite, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL), "Load Sprite 3");


   

   unsigned char *Temp2 = new unsigned char [Junk.dwDataUnpack]();
   unsigned char *Temp = Temp2;
   bool decoded = true;

   if(Width >180 || Height >180)//:CR_NMNMNM Valid
   {
      byte *pchpack = new BYTE[Junk.dwDataPack]();
      decoded = g_V2Database.m_pDataBuffer[database].TryRead(pchpack,Junk.dwDataPack,dwOffsetData) &&
         t5c::resource::Inflate<t5c::resource::Kind::Sprite>(Temp,&Junk.dwDataUnpack,pchpack,Junk.dwDataPack) == 0;
      delete []pchpack;
      pchpack = NULL;
   }
   else
   {
      decoded = Junk.dwDataPack <= Junk.dwDataUnpack &&
         g_V2Database.m_pDataBuffer[database].TryRead(Temp,Junk.dwDataPack,dwOffsetData);
      Junk.dwDataUnpack = Junk.dwDataPack;
   }
  

   if (!decoded || static_cast<unsigned long long>(Width) * Height > Junk.dwDataUnpack)
   {
      delete[] Temp2;
      lpSpriteSurface->Unlock(Sprite.lpSurface);
      delete lpddColorKey;
      return;
   }

	char *p = (char *)Sprite.lpSurface;
   long lPitch = Sprite.lPitch;

   for (int i = 0; i < Height; i++) {
      for (int j = 0; j < Width; j++) {
         wPal = (*(BYTE *)(Temp+j))*3;
         wRed = (lpPal[wPal])>>lpDXDirectDraw->bRDown;
         wGreen = (lpPal[wPal+1])>>lpDXDirectDraw->bGDown;
         wBlue = (lpPal[wPal+2])>>lpDXDirectDraw->bBDown;
         
         wColor = (wRed<<lpDXDirectDraw->bRUp)+(wGreen<<lpDXDirectDraw->bGUp)+(wBlue<<lpDXDirectDraw->bBUp);
         
         p[(j<<1)+1] = (BYTE)(wColor >> 8);
         p[(j<<1)] = (BYTE)(wColor & 0xFF);
      }
      p += lPitch;
      Temp += Width;
   }
	delete[] Temp2;
	
	lpSpriteSurface->Unlock(Sprite.lpSurface);

	delete lpddColorKey;
}

unsigned short Sprite::GetWidth(void) {
// Return Sprite Width
   return Width;
}

unsigned short Sprite::GetHeight(void) {
// Return Sprite Height
   return Height;
}

unsigned short Sprite::GetTransColor(void) {
// Return Sprite TransColor
   return TransColor;
}

LPDIRECTDRAWSURFACE Sprite::GetSurface(void) {
// Return SpirteSurface
   return lpSpriteSurface;
}

RECT *Sprite::GetRect(void) {
    return &SpriteRect;
}

void Sprite::GetSpriteDC(HDC *hdc) {
    lpSpriteSurface->GetDC(hdc);
}

void Sprite::ReleaseSpriteDC(HDC hdc) {
    lpSpriteSurface->ReleaseDC(hdc);
}

void Sprite::DrawSprite(int xPos, int yPos, RECT *Clip, RECT *OutBound, RECT *Wrap, LPDIRECTDRAWSURFACE ToBlit, char FX, signed char Format, BOOL ParamDither) {
    // Draw a Bitmap to Screen
    if (!lpSpriteSurface){       
        return;
    }
   memcpy(&sourceRect, &SpriteRect, sizeof(RECT));

	if (FX == 1) {
		destRect.left          = xPos+FlipxCor;
		destRect.top           = yPos+FlipyCor;
		destRect.right         = xPos+Width+FlipxCor;
		destRect.bottom        = yPos+Height+FlipyCor;
	} else {
		destRect.left          = xPos+xCor;
		destRect.top           = yPos+yCor;
		destRect.right         = xPos+Width+xCor;
		destRect.bottom        = yPos+Height+yCor;
	}

	if (Clip) {
	// Clip Border ?
		LeftBorder   = Clip->left;
		RightBorder  = Clip->right;
		TopBorder    = Clip->top;
		BottomBorder = Clip->bottom;

        if (destRect.left > RightBorder){
            return;
        }
		if (destRect.right > RightBorder) {
			sourceRect.right  = SpriteRect.right - (destRect.right   - RightBorder);
			destRect  .right  = RightBorder;
		}
        if (destRect.top > BottomBorder){
            return;
        }
		if (destRect.bottom > BottomBorder) {
			sourceRect.bottom = SpriteRect.bottom - (destRect.bottom - BottomBorder);
			destRect  .bottom = BottomBorder;
		}
        if (destRect.right < LeftBorder){
            return;
        }
		if (destRect.left < LeftBorder) {
			sourceRect.left  = SpriteRect.left + (LeftBorder - destRect.left);
			destRect  .left  = LeftBorder;
		}
        if (destRect.bottom < TopBorder){
            return;
        }
		if (destRect.top < TopBorder) {
			sourceRect.top  = SpriteRect.top + (TopBorder - destRect.top);
			destRect  .top  = TopBorder;
		}
	}

	if (Wrap) {
	// Wrap Sprite around the Screen ?
		LeftBorder   = Wrap->left;
		RightBorder  = Wrap->right;
		TopBorder    = Wrap->top;
		BottomBorder = Wrap->bottom;

		memset(Dest,   0, sizeof(RECT)*4);
		memset(Source, 0, sizeof(RECT)*4);

   	// Out of Bound ?
		if (destRect.left >= RightBorder) {
			destRect.left  -= RightBorder;
			destRect.right -= RightBorder;
		}
		if (destRect.right < LeftBorder) {
			destRect.left  += RightBorder;
			destRect.right += RightBorder;
		}

		if (destRect.top >= BottomBorder) {
			destRect.top    -= BottomBorder;
			destRect.bottom -= BottomBorder;
		}
		if (destRect.bottom < TopBorder) {
			destRect.top    += BottomBorder;
			destRect.bottom += BottomBorder;
		}

		if (destRect.left < LeftBorder) {
			Dest[0].left  = Dest[2].left  = RightBorder + destRect.left;
			Dest[0].right = Dest[2].right = RightBorder;
			Dest[1].left  = Dest[3].left  = LeftBorder;
			Dest[1].right = Dest[3].right = destRect.right;

			Source[0].left  = Source[2].left  = sourceRect.left;
			Source[0].right = Source[2].right = sourceRect.left - destRect.left;
			Source[1].left  = Source[3].left  = Source[0].right;
			Source[1].right = Source[3].right = sourceRect.right;
		} else if (destRect.right > RightBorder) {
			Dest[0].left  = Dest[2].left  = destRect.left;
			Dest[0].right = Dest[2].right = RightBorder;
			Dest[1].left  = Dest[3].left  = LeftBorder;
			Dest[1].right = Dest[3].right = destRect.right - RightBorder;

			Source[0].left  = Source[2].left  = sourceRect.left;
			Source[0].right = Source[2].right = sourceRect.left+RightBorder-destRect.left;
			Source[1].left  = Source[3].left  = Source[0].right;
			Source[1].right = Source[3].right = sourceRect.right;
		} else {
			Dest[0].left  = destRect.left;
			Dest[0].right = destRect.right;
			Dest[2].left  = destRect.left;
			Dest[2].right = destRect.right;

			Source[0].left  = sourceRect.left;
			Source[0].right = sourceRect.right;
			Source[2].left  = sourceRect.left;
			Source[2].right = sourceRect.right;
		}

		if (destRect.top < TopBorder) {
			Dest[0].top    = Dest[1].top    = BottomBorder + destRect.top;
			Dest[0].bottom = Dest[1].bottom = BottomBorder;
			Dest[2].top    = Dest[3].top    = TopBorder;
			Dest[2].bottom = Dest[3].bottom = destRect.bottom;

			Source[0].top    = Source[1].top    = sourceRect.top;
			Source[0].bottom = Source[1].bottom = sourceRect.top - destRect.top;
			Source[2].top    = Source[3].top    = Source[0].bottom;
			Source[2].bottom = Source[3].bottom = sourceRect.bottom;
		} else if (destRect.bottom > BottomBorder) {
			Dest[0].top    = Dest[1].top    = destRect.top;
			Dest[0].bottom = Dest[1].bottom = BottomBorder;
			Dest[2].top    = Dest[3].top    = TopBorder;
			Dest[2].bottom = Dest[3].bottom = destRect.bottom - BottomBorder;

			Source[0].top    = Source[1].top    = sourceRect.top;
			Source[0].bottom = Source[1].bottom = sourceRect.top+BottomBorder - destRect.top;
			Source[2].top    = Source[3].top    = Source[0].bottom;
			Source[2].bottom = Source[3].bottom = sourceRect.bottom;
		} else {
			Dest[0].top    = destRect.top;
			Dest[0].bottom = destRect.bottom;
			Dest[1].top    = destRect.top;
			Dest[1].bottom = destRect.bottom;

			Source[0].top    = sourceRect.top;
			Source[0].bottom = sourceRect.bottom;
			Source[1].top    = sourceRect.top;
			Source[1].bottom = sourceRect.bottom;
		}

		if (FX == 1) {
			LPDIRECTDRAWSURFACE lpNewSurface;
			DDSURFACEDESC Sprite;
			LPDDCOLORKEY lpddColorKey;
			DDBLTFX DDBltFx;

         ZeroMemory(&Sprite, sizeof(Sprite));
			Sprite.dwSize            = sizeof(Sprite);
			Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
			Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
			Sprite.dwHeight          = Height;
			Sprite.dwWidth           = Width;

			DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite");

			lpddColorKey = new DDCOLORKEY;
			memset(lpddColorKey, TransColor, sizeof(DDCOLORKEY));
	
			DXDErrorHandle(lpNewSurface->SetColorKey(DDCKEY_SRCBLT, lpddColorKey), "Draw Sprite 2");

			memset(&DDBltFx, 0, sizeof(DDBltFx));
			DDBltFx.dwSize = sizeof(DDBltFx);
			DDBltFx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
            
			lpNewSurface->Blt(NULL, lpSpriteSurface, NULL, DDBLT_WAIT | DDBLT_DDFX, &DDBltFx);

			delete lpddColorKey;

			for (int i = 0; i < 4; i++) {
				if (Format < 0) {
					int Left   = Dest[i].left;
					int Right  = Dest[i].right;
					int Top    = Dest[i].top;
					int Bottom = Dest[i].bottom;
					Dest[i].left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
					Dest[i].right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) */ 2) * 3) / 100
					Dest[i].top    = Top  + ((Bottom-Top)*(100+Format)/200); 
					Dest[i].bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
				}
				const HRESULT terrainBlt=ToBlit->Blt(&Dest[i], lpNewSurface, &Source[i], DDBLT_WAIT | (fTransparent ? DDBLT_KEYSRC : NULL), NULL);
                t5c::world_capture::FrameScope::TerrainTransitionWrite(ToBlit,lpNewSurface,Dest[i],Source[i],terrainBlt,true);
			}

			lpNewSurface->Release();
		} else {
			for (int i = 0; i < 4; i++) {
				if (Format < 0) {
					int Left   = Dest[i].left;
					int Right  = Dest[i].right;
					int Top    = Dest[i].top;
					int Bottom = Dest[i].bottom;
					Dest[i].left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
					Dest[i].right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) / 2) * 3) / 100
					Dest[i].top    = Top  + ((Bottom-Top)*(100+Format)/200); 
					Dest[i].bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
				}
                
				const HRESULT terrainBlt=ToBlit->Blt(&Dest[i], lpSpriteSurface, &Source[i], DDBLT_WAIT | (fTransparent ? DDBLT_KEYSRC : NULL), NULL);
                t5c::world_capture::FrameScope::TerrainTransitionWrite(ToBlit,lpSpriteSurface,Dest[i],Source[i],terrainBlt,fTransparent || Format<0);
			}
		}
	} else {
		if (FX == 1) {
			LPDIRECTDRAWSURFACE lpNewSurface;
			DDSURFACEDESC Sprite;
			LPDDCOLORKEY lpddColorKey;
			DDBLTFX DDBltFx;

         ZeroMemory(&Sprite, sizeof(Sprite));
			Sprite.dwSize            = sizeof(Sprite);
			Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
			Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
			Sprite.dwHeight          = Height;
			Sprite.dwWidth           = Width;
	
            DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");
            
            lpddColorKey = new DDCOLORKEY;
            memset(lpddColorKey, TransColor, sizeof(DDCOLORKEY));
            
            DXDErrorHandle(lpNewSurface->SetColorKey(DDCKEY_SRCBLT, lpddColorKey), "Draw Sprite 4");
            
            memset(&DDBltFx, 0, sizeof(DDBltFx));
            DDBltFx.dwSize = sizeof(DDBltFx);
            DDBltFx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
            
			lpNewSurface->Blt(NULL, lpSpriteSurface, NULL, DDBLT_WAIT | DDBLT_DDFX, &DDBltFx);

			delete lpddColorKey;

			if (Format < 0) {
				int Left   = destRect.left;
				int Right  = destRect.right;
				int Top    = destRect.top;
				int Bottom = destRect.bottom;
				destRect.left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
				destRect.right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) / 2) * 3) / 100
				destRect.top    = Top  + ((Bottom-Top)*(100+Format)/200); 
				destRect.bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
			}
            if (Format < 0){
                const HRESULT terrainBlt=ToBlit->Blt(&destRect, lpNewSurface, &sourceRect, DDBLT_WAIT | (fTransparent ? DDBLT_KEYSRC : NULL), NULL);
                t5c::world_capture::FrameScope::TerrainTransitionWrite(ToBlit,lpNewSurface,destRect,sourceRect,terrainBlt,true);
            }else{
                const HRESULT terrainBlt=ToBlit->BltFast(destRect.left, destRect.top, lpNewSurface, &sourceRect, DDBLTFAST_WAIT | (fTransparent ? DDBLTFAST_SRCCOLORKEY : NULL));
                t5c::world_capture::FrameScope::TerrainTransitionWrite(ToBlit,lpNewSurface,destRect,sourceRect,terrainBlt,true);
            }
            lpNewSurface->Release();
        } else  {
            if (Format < 0) {
                int Left   = destRect.left;
                int Right  = destRect.right;
                int Top    = destRect.top;
                int Bottom = destRect.bottom;
                destRect.left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
                destRect.right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) / 2) * 3) / 100
                destRect.top    = Top  + ((Bottom-Top)*(100+Format)/200); 
                destRect.bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
            }
            if (Format < 0) {

			   const HRESULT terrainBlt=ToBlit->Blt(&destRect, lpSpriteSurface, &sourceRect, DDBLT_WAIT | (fTransparent ? DDBLT_KEYSRC : NULL), NULL);
                t5c::world_capture::FrameScope::TerrainTransitionWrite(ToBlit,lpSpriteSurface,destRect,sourceRect,terrainBlt,fTransparent || Format<0);
         } 
            else 
            {
               if ((g_SaveGame.GetOptionsParam()->bDitherGraph && Dither) || ParamDither) 
               {
                  /*
                  DDSURFACEDESC ddsd;
                  DDSURFACEDESC ddsd2;
	               memset(&ddsd, 0, sizeof(DDSURFACEDESC));
	               ddsd.dwSize = sizeof(DDSURFACEDESC);
	               memset(&ddsd2, 0, sizeof(DDSURFACEDESC));
	               ddsd2.dwSize = sizeof(DDSURFACEDESC);
                   if( ToBlit->IsLost() == DD_OK ){
                      LOG << "VALUE OF LPSPRITESURFACE: " << (int)lpSpriteSurface << "\r\n";
	                   lpSpriteSurface->Lock(NULL, &ddsd, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL);
                      LOG << "VALUE OF TOBLIT: " << (int)ToBlit << "\r\n";
                      ToBlit->Lock(NULL, &ddsd2, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL);

   	                short *p = (short *)((char*)ddsd.lpSurface + sourceRect.top * ddsd.lPitch);
   	                short *q = (short *)((char*)ddsd2.lpSurface + ((destRect.left - sourceRect.left)<<1) + destRect.top * ddsd2.lPitch);
                      int i, j, a;
                      for (j = sourceRect.top; j < sourceRect.bottom; j++) {
                         if ((destRect.top + j - sourceRect.top) % 2)
                            a = (sourceRect.left % 2) + sourceRect.left;
                         else
                             a = 1+(sourceRect.left % 2) + sourceRect.left;
                         for (i = a; i < sourceRect.right; i+=2) {
                             if (p[i] != TransColor)
                                 q[i] = p[i];
                         }
                         p += ddsd.lPitch>>1;
                         q += ddsd2.lPitch>>1;
                      }
                   
                      lpSpriteSurface->Unlock(ddsd.lpSurface);
                      ToBlit->Unlock(ddsd2.lpSurface);
                   }
                   */

                  if((destRect.right -destRect.left) >1 && (destRect.bottom -destRect.top) >0)
                  {
                     LPDIRECTDRAWSURFACE lpNewSurface;
                     DDSURFACEDESC Sprite;
                  

                     //Construit un sprite temporaire, on blit la zone du back dans ce sprite...
                     ZeroMemory(&Sprite, sizeof(Sprite));
                     Sprite.dwSize            = sizeof(Sprite);
                     Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
                     Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
                     Sprite.dwHeight          = destRect.bottom-destRect.top;
                     Sprite.dwWidth           = destRect.right -destRect.left;
                  
                     DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");
                  
                  
                     RECT destRectTmp;
                     destRectTmp.left   = 0;
                     destRectTmp.top    = 0;
                     destRectTmp.right  = destRect.right -destRect.left;
                     destRectTmp.bottom = destRect.bottom-destRect.top;
                  
                  
                     // The Rust blend reads the background; do not call it with an uninitialized
                     // work surface if the DirectDraw copy fails.
                     if (SUCCEEDED(lpNewSurface->BltFast(0,0, ToBlit, &destRect, DDBLTFAST_WAIT)))
                     {
                        if (SUCCEEDED(TransAlphaImproved(lpSpriteSurface, lpNewSurface, 0,0,0,0, sourceRect, 140, TransColor, 16))) {
                           ToBlit->BltFast(destRect.left, destRect.top, lpNewSurface, &destRectTmp, DDBLTFAST_WAIT);
                           t5c::world_capture::FrameScope::TerrainUncertainWrite(ToBlit,destRect);
                        }
                     }
                  
                     lpNewSurface->Release();
                  }
               } 
               else 
               {                
                   const HRESULT terrainBlt=ToBlit->Blt(&destRect, lpSpriteSurface, &sourceRect, DDBLT_WAIT | (fTransparent ? DDBLT_KEYSRC : NULL), NULL);
                t5c::world_capture::FrameScope::TerrainTransitionWrite(ToBlit,lpSpriteSurface,destRect,sourceRect,terrainBlt,fTransparent || Format<0);
                   //ToBlit->BltFast(destRect.left, destRect.top, lpSpriteSurface, &sourceRect, DDBLTFAST_WAIT | (fTransparent ? DDBLTFAST_SRCCOLORKEY : NULL));
               }
         }
        }	
    }
}

void Sprite::LoadPalette(char *ID) 
{
   lpSpritePal = CV2PalManager::GetInstance()->GetPalIndex(ID,1);
}

LPPALETTEENTRY Sprite::GetPalette(void) {
	return lpSpriteEntry;
}

void Sprite::SetPalette(void) {
// Set the Palette
   //LPPALETTEENTRY lpPal;
   //lpPal = new PALETTEENTRY [DEFAULT_COLORS];
   //memset(lpPal, 0, sizeof(PALETTEENTRY) << DEFAULT_BPP);
   //for (int i=0; i < DEFAULT_COLORS; i++) 
      //lpPal[i].peFlags = PC_NOCOLLAPSE;
   
//   lpDXDirectDraw->lpdd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256 | DDPCAPS_INITIALIZE, lpPal, &lpSpritePalette, NULL)
   //if ((lpDXDirectDraw->lpdd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256 | 
	//	                     DDPCAPS_INITIALIZE, lpPal, &lpSpritePalette, 
    //                       NULL)) != DD_OK) { }
	// Can't initialize the palette.

	//lpSpritePalette->SetEntries(NULL, 0, 256, lpSpriteEntry);
	//lpSpriteSurface->SetPalette(lpSpritePalette);

	//delete lpPal;

	//DXDSetPalette(lpSpriteEntry);
}

//////////////////////////////////////////////////////////////////////////////////
// TransAlphaImproved - 
//////////////////////////////////////////////////////////////////////////////////
HRESULT Sprite::TransAlphaImproved(LPDIRECTDRAWSURFACE src, LPDIRECTDRAWSURFACE dest,LONG lDestX, LONG lDestY,LONG lDestW,LONG lDestH, RECT srcRect, WORD ALPHA, DWORD ColorKey, WORD BPP)
{
   return t5c::render::BlendLockedSpriteRgb565(src, dest, lDestX, lDestY, srcRect,
       ALPHA, ColorKey, BPP);
}
