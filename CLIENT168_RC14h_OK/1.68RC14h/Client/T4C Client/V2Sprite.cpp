#include "pch.h"
#include <windows.h>
#include "RustSpriteBlend.h"
#include "RustSpriteGlow.h"
#include "RustNckDraw.h"
#include "SpriteSurfaceContour.h"
#pragma warning( disable : 4786 )
#include "V2Sprite.h"
#include "WorldCapture.h"
#include "SpriteReferenceDiagnostic.h"
#include "ArmorSignReference.h"
#include "BenchReference.h"
#include "WarningBox.h"
#include "IDirectXDraw.h"
#include "V2Database.h"
#include "PowerDebug.h"
#include "Random.h"
#include <stdio.h>
#include "global.h"
#include "App.h"
#include "Sprite.h"
#include "V2PalManager.h"
#include "MacroHandler.h"
#include "VisualObjectList.h"

#define _RGB16BIT555_T(r,g,b) ((b & 31) + ((g & 31) << 5) + ((r & 31) << 10))
#define _RGB16BIT565_T(r,g,b) ((b & 31) + ((g & 63) << 5) + ((r & 31) << 11))
#define _RGB32BIT_T(a,r,g,b) ((b) + ((g) << 8) + ((r) << 16) + ((a) << 24))


extern BOOL OVERLAP;
extern WORD bColor;

/*********************************************************************************
* Constructor
*
*********************************************************************************/
CV2Sprite::CV2Sprite( void )
{
   m_pRefDataPal     = NULL;
   m_lpV2SpriteInfo  = NULL;
   m_pTempSprite     = NULL;
}


/*********************************************************************************
* Destructor
*
*********************************************************************************/
CV2Sprite::~CV2Sprite( void )
{
   Release();
}



/*********************************************************************************
* Release the Database Object
*
*********************************************************************************/
void CV2Sprite::Release( void )
{
   if (!m_strName.empty() && !g_boQuitApp) 
   {
      g_V2Database.Release(m_strName.c_str());
      m_pRefDataPal = NULL;
      m_strName = "";
   }
}

/**********************************************************************************
 * Load a Sprite from the database.
 * 
 * @PARAM dwRelativeIndex The Index to start the search in the Database. If it's
 * 0, the search will start from the last index and the search will go backward,
 * if it's less than 0, the search will start from the specified index and the
 * search will go forward. This is to optimized multiple sprite loading.
 *
 *   LPCTSTR lpszID,                // ID of the Sprite
 *   DWORD dwRelativeIndex,         // The Index to start the search in the Database.
 *   int iPalID                     // ID nb of the Pal
 *
 * @REMARK This is a wrapper method around CreateSprite. It was introduce to be
 * backward compatble with the old sprite class.
 * 
 * @RETURN Return the Index of the current Sprite ID (usefull to make a 
 * relative index search).
 *
 *********************************************************************************/
DWORD CV2Sprite::LoadSprite(LPCTSTR lpszID,DWORD dwRelativeIndex,int iPalID)
{
   return CreateSprite(lpszID, dwRelativeIndex, iPalID);
}

void CV2Sprite::LoadSpriteData(BYTE* pData, BYTE* pPal, int dwWidth, int dwHeight)
{
    if(m_lpV2SpriteInfo )
       delete m_lpV2SpriteInfo;
    m_lpV2SpriteInfo = NULL;


    m_lpV2SpriteInfo = new V2SPRITEINFO;
    m_lpV2SpriteInfo->Header.dwCompType      = COMP_DD;
    m_lpV2SpriteInfo->Header.flag1           = 1;
    m_lpV2SpriteInfo->Header.dwWidth         = dwWidth;
    m_lpV2SpriteInfo->Header.dwHeight        = dwHeight;
    m_lpV2SpriteInfo->Header.shOffX1         = 0;
    m_lpV2SpriteInfo->Header.shOffY1         = 0;
    m_lpV2SpriteInfo->Header.shOffX2         = 0;
    m_lpV2SpriteInfo->Header.shOffY2         = 0;
    m_lpV2SpriteInfo->Header.ushTransparency = 3;
    m_lpV2SpriteInfo->Header.ushTransColor   = 255;
    m_lpV2SpriteInfo->Header.dwDataUnpack    = NULL;
    m_lpV2SpriteInfo->Header.dwDataPack      = NULL;


    WORD wWidth  = m_lpV2SpriteInfo->Header.dwWidth;
    WORD wHeight = m_lpV2SpriteInfo->Header.dwHeight;

    {
       DDSURFACEDESC Surface; 
       ZeroMemory(&Surface, sizeof(Surface)); 
       Surface.dwSize          = sizeof(Surface); 
       Surface.dwFlags         = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH; 
       Surface.ddsCaps.dwCaps  = DDSCAPS_SYSTEMMEMORY; 
       Surface.dwWidth         = wWidth; 
       Surface.dwHeight        = wHeight; 
       DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Surface, &m_lpV2SpriteInfo->Data.lpDDSurface, NULL), "Cheap Ass"); 
    }

    DDSURFACEDESC Surface;
    memset(&Surface, 0, sizeof(Surface));
    Surface.dwSize = sizeof(Surface);
    
    WORD wPal, wRed, wGreen, wBlue, wColor;
    
    LPBYTE lpPal = pPal;
    wPal = m_lpV2SpriteInfo->Header.ushTransColor*3;
    
    wRed   = (lpPal[wPal  ])>>lpDXDirectDraw->bRDown;
    wGreen = (lpPal[wPal+1])>>lpDXDirectDraw->bGDown;
    wBlue  = (lpPal[wPal+2])>>lpDXDirectDraw->bBDown;
    
    
    DDCOLORKEY ColorKey;
    ColorKey.dwColorSpaceLowValue  =_RGB16BIT565_T(wRed,wGreen,wBlue);
    ColorKey.dwColorSpaceHighValue =_RGB16BIT565_T(wRed,wGreen,wBlue);
    m_lpV2SpriteInfo->Data.lpDDSurface->SetColorKey(DDCKEY_SRCBLT, &ColorKey); 
    
    
    m_lpV2SpriteInfo->Data.lpDDSurface->Lock(NULL, &Surface,DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL);
    
    LPBYTE lpbDest = (LPBYTE)Surface.lpSurface;
    LPBYTE lpbSource = pData;
    long   lPitch = Surface.lPitch;
    
    //WORD wPal, wRed, wGreen, wBlue, wColor;
    
    
    for (int i = 0; i < wHeight; i++) 
    {
       for (int j = 0; j < wWidth; j++) 
       {
          wPal = (*(BYTE *)(lpbSource+j))*3;
          wRed = (lpPal[wPal])>>lpDXDirectDraw->bRDown;
          wGreen = (lpPal[wPal+1])>>lpDXDirectDraw->bGDown;
          wBlue = (lpPal[wPal+2])>>lpDXDirectDraw->bBDown;
          wColor = (wRed<<lpDXDirectDraw->bRUp)+(wGreen<<lpDXDirectDraw->bGUp)+(wBlue<<lpDXDirectDraw->bBUp);
          
          lpbDest[(j<<1)+1] = (BYTE)(wColor >> 8);
          lpbDest[(j<<1)] = (BYTE)(wColor & 0xFF);
       }
       lpbDest += lPitch;
       lpbSource += wWidth;
    }
    m_lpV2SpriteInfo->Data.lpDDSurface->Unlock(Surface.lpSurface);
}

/**********************************************************************************
 * Load a Sprite from the database.
 * 
 * @PARAM dwRelativeIndex The Index to start the search in the Database. If it's
 * 0, the search will start from the last index and the search will go backward,
 * if it's less than 0, the search will start from the specified index and the
 * search will go forward. This is to optimized multiple sprite loading.
 *
 *   LPCTSTR lpszID,                // ID of the Sprite
 *   DWORD dwRelativeIndex,         // The Index to start the search in the Database.
 *   int iPalID                     // ID nb of the Pal
 *
 *
 * @RETURN Return the Index of the current Sprite ID (usefull to make a 
 * relative index search).
 *********************************************************************************/
DWORD CV2Sprite::CreateSprite(LPCTSTR lpszID,DWORD dwRelativeIndex,int iPalID)
{
    DWORD dwIdxPos = 0;
	if (lpszID != "") { //BLBL on essaye même pas de charger un sprite sans nom..

	   if (!m_pRefDataPal) 
	   {
		   if (CV2PalManager::GetInstance()->m_plRefPal.GetPalette() == nullptr) // DaP ajout
			   CV2PalManager::GetInstance()->m_plRefPal.LoadPalette("Bright1"); // DaP ajout
		  m_pRefDataPal = CV2PalManager::GetInstance()->GetPal(lpszID, iPalID);
	   }

	   
	   if (m_strName.empty()) 
	   {
			if(iPalID == 1)
			 dwIdxPos = g_V2Database.LoadSprite(lpszID, &m_lpV2SpriteInfo, dwRelativeIndex,m_pRefDataPal,iPalID);
			else
			 dwIdxPos = g_V2Database.LoadSprite(lpszID, &m_lpV2SpriteInfo, dwRelativeIndex,m_pRefDataPal,0);
      
			m_strName = lpszID;
      
		  // If the sprite doesn't exist.
		  if (!dwIdxPos) 
		  {
			  if (CV2PalManager::GetInstance()->m_plRefPal.GetPalette() == nullptr) // DaP ajout
				  CV2PalManager::GetInstance()->m_plRefPal.LoadPalette("Bright1"); // DaP ajout
			 // Load a Default Sprite
			 m_pRefDataPal = CV2PalManager::GetInstance()->GetPal("", iPalID);
			 dwIdxPos = g_V2Database.LoadSprite("Black Tile", &m_lpV2SpriteInfo, dwRelativeIndex,m_pRefDataPal,1);
			 m_strName = "Black Tile";
         
			 char strTmp[100];
			 sprintf(strTmp,"SPRITE ERROR1 [%s]\n",lpszID);
			 OutputDebugString(strTmp);
		  }
	   }
   }else{//BLBL pour les sprites vides on crée des black tile :

		if (CV2PalManager::GetInstance()->m_plRefPal.GetPalette() == nullptr) // DaP ajout
			CV2PalManager::GetInstance()->m_plRefPal.LoadPalette("Bright1"); // DaP ajout
			 // Load a Default Sprite
			 m_pRefDataPal = CV2PalManager::GetInstance()->GetPal("", iPalID);
			 dwIdxPos = g_V2Database.LoadSprite("Black Tile", &m_lpV2SpriteInfo, dwRelativeIndex,m_pRefDataPal,1);
			 m_strName = "Black Tile";
         
	
   }
   t5c::sprite_reference::Loaded(lpszID,*this);
   t5c::armor_reference::Loaded(lpszID,*this);
   t5c::bench_reference::Loaded(lpszID,*this);
   return dwIdxPos;
}

/**********************************************************************************
 * Load a Sprite from the database.
 * 
 * @PARAM dwRelativeIndex The Index to start the search in the Database. If it's
 * 0, the search will start from the last index and the search will go backward,
 * if it's less than 0, the search will start from the specified index and the
 * search will go forward. This is to optimized multiple sprite loading.
 *
 *   LPCTSTR lpszID,                // ID of the Sprite
 *   DWORD dwRelativeIndex,         // The Index to start the search in the Database.
 *   LPBYTE iPalID,                 // ID nb of the Pal
 *   int iPalIndex
 *
 *
 * @RETURN Return the Index of the current Sprite ID (usefull to make a 
 * relative index search).
 *********************************************************************************/
DWORD CV2Sprite::CreateSpriteByPal(LPCTSTR lpszID,DWORD dwRelativeIndex,LPBYTE iPalID,int iPalIndex)
{
	m_pRefDataPal   = iPalID;

   DWORD dwIdxPos = 0;
   if (m_strName.empty()) 
   {
      dwIdxPos = g_V2Database.LoadSprite(lpszID, &m_lpV2SpriteInfo, dwRelativeIndex,m_pRefDataPal,0);
      m_strName = lpszID;
      
      // If the sprite doesn't exist.
      if (!dwIdxPos) 
      {
		  if (CV2PalManager::GetInstance()->m_plRefPal.GetPalette() == nullptr) // DaP ajout
			  CV2PalManager::GetInstance()->m_plRefPal.LoadPalette("Bright1"); // DaP ajout
         // Load a Default Sprite
         m_pRefDataPal = CV2PalManager::GetInstance()->GetPal("", 1);
         dwIdxPos = g_V2Database.LoadSprite("Black Tile", &m_lpV2SpriteInfo, dwRelativeIndex,m_pRefDataPal,1);
         m_strName = "Black Tile";
         
         char strTmp[100];
         sprintf(strTmp,"SPRITE ERROR2 [%s]\n",lpszID);
         OutputDebugString(strTmp);
      }
   }
   
   t5c::sprite_reference::Loaded(lpszID,*this);
   t5c::armor_reference::Loaded(lpszID,*this);
   t5c::bench_reference::Loaded(lpszID,*this);
   return dwIdxPos;
}


/*********************************************************************************
 * Get the Transparent Color of the Sprite.
 *********************************************************************************/
BYTE CV2Sprite::GetTransColor( )
{
   return (BYTE)m_lpV2SpriteInfo->Header.ushTransColor;
}

/*********************************************************************************
 * Get the Transparent Flag of the Sprite.
 *********************************************************************************/
BOOL CV2Sprite::GetfTransparent( )
{
    if (m_lpV2SpriteInfo != NULL) return m_lpV2SpriteInfo->Header.ushTransparency;
	else return 0;
}

/*********************************************************************************
 * Get the X Translation value of the Sprite.
 *********************************************************************************/
short CV2Sprite::GetCX( )
{
   return m_lpV2SpriteInfo->Header.shOffX1;
}

/*********************************************************************************
 * Get the Y Translation value of the Sprite.
 *********************************************************************************/
short CV2Sprite::GetCY( )
{
   return m_lpV2SpriteInfo->Header.shOffY1;
}

/*********************************************************************************
 * Get the  Flip X Translation value of the Sprite.
 *********************************************************************************/
short CV2Sprite::GetFCX( )
{
   return m_lpV2SpriteInfo->Header.shOffX2;
}

/*********************************************************************************
 * Get the  Flip Y Translation value of the Sprite.
 *********************************************************************************/
short CV2Sprite::GetFCY( )
{
   return m_lpV2SpriteInfo->Header.shOffY2;
}

/*********************************************************************************
 * Get the Width of the Sprite in pixel.
 *********************************************************************************/
WORD CV2Sprite::GetWidth( )
{
	if (m_lpV2SpriteInfo == nullptr) // DaP ajout (je crois)
		return NULL; // DaP ajout (je crois)
    return m_lpV2SpriteInfo->Header.dwWidth;
}

/*********************************************************************************
 * Get the Height of the Sprite in pixel.
 *********************************************************************************/
WORD CV2Sprite::GetHeight( )
{
    return m_lpV2SpriteInfo->Header.dwHeight;
	
}

/**********************************************************************************
 * Get the Direct Draw Surface Memory of the Sprite.
 * 
 * @REMARK This method will only work if the Sprite is a V2SPRITE_DD type (Direct
 * Draw). It is used to make dynamic smoothing.
 * 
 * @WARNING You need to call ReleaseSurfaceMemory when you no longer need the
 * surface memory ptr.
 *
 * @RETURN The surface memory ptr.
 *********************************************************************************/
LPWORD CV2Sprite::GetSurfaceMemory()
{
   DDSURFACEDESC ddsd;
   ZeroMemory(&ddsd, sizeof(ddsd));
   ddsd.dwSize = sizeof(ddsd);

   if (m_lpV2SpriteInfo->Header.dwCompType == COMP_DD) 
   {
      m_lpV2SpriteInfo->Data.lpDDSurface->Lock(NULL, &ddsd, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL);
   } 
   else 
   {
      m_pTempSprite = new Sprite; 
      m_pTempSprite->Create(GetWidth(), GetHeight(), FALSE, 0, 0, 0, 0, 0); 
      V2SPRITEFX spriteFX;
      ZeroMemory(&spriteFX, sizeof(V2SPRITEFX));
      spriteFX.lpDirectDrawSurface = m_pTempSprite->GetSurface();
      DrawSpriteN(0, 0, &spriteFX);
      ddsd.lpSurface = m_pTempSprite->GetSurfaceMemory();
   }
   return (LPWORD)(ddsd.lpSurface);
}


/**********************************************************************************
 * Release a Surface Memory ptr.
 *********************************************************************************/
void CV2Sprite::ReleaseSurfaceMemory(LPWORD lpb)
{
   if (m_lpV2SpriteInfo->Header.dwCompType == COMP_DD) 
   {
      m_lpV2SpriteInfo->Data.lpDDSurface->Unlock((LPBYTE)lpb);
   } 
   else 
   {
      m_pTempSprite->ReleaseSurfaceMemory(lpb);
      m_pTempSprite->Release();
      delete m_pTempSprite;
      m_pTempSprite = NULL;
   }
}
/**********************************************************************************
 * This function get the type of the current Sprite.
 *********************************************************************************/
BYTE CV2Sprite::GetType( )
{
   return (BYTE)m_lpV2SpriteInfo->Header.dwCompType;
}

/**********************************************************************************
 * Draw a Sprite to a Surface Memory. 
 *
 * @PARAM xPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM yPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM Clip This is an exclusive clipping area (everything outside the clipping 
 * area will not be displayed). 
 *
 * @PARAM Wrap This is the wrap area. It is like the clipping area but everything 
 * rendered outside the wrap area is rendered at the opposite side of the surface.
 * This is essential for the algorithm of the graphic engine.
 *
 * @PARAM ToBlit This is the Target Surface to render the sprite on. If it's not 
 * specifed, the default value is the Backbuffer Surface (called the Complex Surface).
 *
 * @PARAM ParamDither This is the transpancy Value, it is TRUE or FALSE. If this value
 * is true, the sprite renderer will use dithering to render the sprite. The dither 
 * patern is as follow. 1 pixel visible, 1 pixel invisible. This simulate a 50%
 * alpha rendering.
 *
 * @REMARK This is the old format of the DrawSprite and it is there to keep a 
 * compatibility with the old code.
 *
 * @WARNING You should NOT use this method. Instead, use the other version of the 
 * DrawSprite method: DrawSprite(int xPos, int yPos, LPV2SPRITEFX FX)
 *********************************************************************************/
void CV2Sprite::DrawSprite(int xPos,int yPos,RECT *Clip,RECT *OutBound,RECT *Wrap,
                     LPDIRECTDRAWSURFACE ToBlit,char FX,signed char Format,BOOL ParamDither)
{
   V2SPRITEFX spritefx;
   ZeroMemory(&spritefx, sizeof(V2SPRITEFX));
   
   spritefx.lpClipRect = Clip;
   spritefx.lpWrapRect = Wrap;
   spritefx.lpDirectDrawSurface = ToBlit;
   if (FX)
      spritefx.dwFX |= FX_LEFTRIGHTMIRROR;
   if (ParamDither)
      spritefx.dwFX  |= FX_DITHER;
   
   DrawSpriteN(xPos, yPos, &spritefx); 
}

/**********************************************************************************
* Draw a Sprite to a Surface Memory. 
 *
 * @PARAM xPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM yPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM FX This specifed any special behavior when rendering the sprite. Please 
 * refer to V2SPRITEFX for more information about this parameters.
 *
 * @RETURN Return value, a non zero value means an error have occured. Return 
 * value will be V2SPRITE_OK if everything worked fine, or ERR_FORMATNOTHANDLE if the 
 * V2SPRITE format is not handled.
 *********************************************************************************/
HRESULT CV2Sprite::DrawSpriteN(LONG xPos,LONG yPos,LPV2SPRITEFX FX)
{
	LPRECT lpRect;
   BOOL   boLocalFX = FALSE;
	HRESULT hResult;
   
   if (!FX) 
   {
		CreateComponent(FX, V2SPRITEFX);
      CreateComponent(lpRect, RECT);
      SetRectangle(lpRect, 0, 0, g_Global.GetScreenW(), g_Global.GetScreenH());
      FX->lpClipRect = lpRect;
      boLocalFX = TRUE;
   }
   if(!m_lpV2SpriteInfo)
	   return 0;//:CR_NMNMNM

   t5c::world_capture::FrameScope::Observe(*this,xPos,yPos,FX,false,255);
   switch (m_lpV2SpriteInfo->Header.dwCompType) 
   {
      case COMP_DD: // RAW
			hResult = DrawDDSprite(xPos, yPos, FX,FALSE,255);
         if (boLocalFX) 
         {
            if (lpRect!=NULL) DeleteComponent(lpRect);//BLBLBL 29 mars 2009 ajout d'un test non NULL
            if (FX != NULL) DeleteComponent(FX);//BLBLBL 29 mars 2009 ajout d'un test non NULL
         }
         return hResult; 
 		
      case COMP_NCK:  // No Color Key;
         if (FX->dwFX & FX_LEFTRIGHTMIRROR) 
         { 
            hResult = DrawNCKMirrorSprite(xPos, yPos, FX);
            if (boLocalFX) 
            {
               DeleteComponent(lpRect);
               DeleteComponent(FX);
            }
            return hResult; 
         } 
         else 
         { 
            hResult = DrawNCKNormalSprite(xPos, yPos, FX); 
            if (boLocalFX) 
            {
               DeleteComponent(lpRect);
               DeleteComponent(FX);
            }
            return hResult;
         }  
      break;
      case COMP_ZIP:
      break;
      case COMP_NULL:
		break;

      default:
      break;
	}

	if (boLocalFX) 
   {
		DeleteComponent(lpRect);
      DeleteComponent(FX);
   }

   return ERR_FORMATNOTHANDLE;
}

/**********************************************************************************
 * Draw a Sprite to a Surface Memory. 
 *
 * @PARAM xPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM yPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM FX This specifed any special behavior when rendering the sprite. Please 
 * refer to V2SPRITEFX for more information about this parameters.
 *
 * @RETURN Return value, a non zero value means an error have occured. Return 
 * value will be V2SPRITE_OK if everything worked fine, or ERR_FORMATNOTHANDLE if the 
 * V2SPRITE format is not handled.
 *
/*********************************************************************************/
HRESULT CV2Sprite::DrawSpriteNSemiTrans(LONG xPos,LONG yPos,LPV2SPRITEFX FX,BOOL bSemiTrans,BYTE chAlphaLevel)
{
   LPRECT lpRect;
   BOOL   boLocalFX = FALSE;
	HRESULT hResult;
   
   if (!FX) 
   {
		CreateComponent(FX, V2SPRITEFX);
      CreateComponent(lpRect, RECT);
      SetRectangle(lpRect, 0, 0, g_Global.GetScreenW(), g_Global.GetScreenH());
      FX->lpClipRect = lpRect;
      boLocalFX = TRUE;
   }

   if(!m_lpV2SpriteInfo)
	   return 0;//:CR_NMNMNM

   t5c::world_capture::FrameScope::Observe(*this,xPos,yPos,FX,bSemiTrans!=FALSE,chAlphaLevel);
   switch (m_lpV2SpriteInfo->Header.dwCompType) 
   {
      case COMP_DD: // RAW
			hResult = DrawDDSprite(xPos, yPos, FX,bSemiTrans,chAlphaLevel);
         if (boLocalFX) 
         {
            if (lpRect != NULL) DeleteComponent(lpRect);//BLBLBL 29 mars 2009 ajout d'un test non NULL
            if (FX != NULL) DeleteComponent(FX);//BLBLBL 29 mars 2009 ajout d'un test non NULL
         }
         return hResult; 
      break;
      case COMP_ZIP:
      break;
      case COMP_NULL:
		break;

      default:
      break;
	}

	if (boLocalFX) 
   {
		DeleteComponent(lpRect);
      DeleteComponent(FX);
   }

   return ERR_FORMATNOTHANDLE;
}

/**********************************************************************************
 * Draw a RAW Sprite to a Surface Memory. 
 *
 * @PARAM xPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM yPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM FX This specifed any special behavior when rendering the sprite. Please 
 * refer to V2SPRITEFX for more information about this parameters.
 *
 * @REMARK The RAW format is the old format and all graphics using this format
 * will be removed from the game eventually. We suggest you use the NCK sprite
 * format.
 *
 * @RETURN Return value, a non zero value means an error have occured. Return 
 * value will be V2SPRITE_OK if everything worked fine, or ERR_FORMATNOTHANDLE if the 
 * V2SPRITE format is not handled.
 *
 *
 * LONG xPos,                     // Horizontal position of the destination.
 * LONG yPos,                     // Vertical position of the destination.
 * LPV2SPRITEFX FX,                    // Specify any special behavior when rendering.
 * BOOL bSemiTrans,
 * BYTE chAlphaLevel
 *
 //*********************************************************************************/
HRESULT CV2Sprite::DrawDDSprite(LONG xPos,LONG yPos,LPV2SPRITEFX FX,BOOL bSemiTrans,BYTE chAlphaLevel)
{
   RECT sourceRectOri, sourceRect,destRect;
   BOOL FullScreen = FALSE;
   WORD wTransOption = 0;
   
   wTransOption = m_lpV2SpriteInfo->Header.ushTransparency;
   if(wTransOption ==4)
      int toto = 1;
   
   
   // Applying Corection
   if (FX) 
   {
      if (!(FX->dwFX & FX_NOCORRECTION)) 
      {
         if (FX->dwFX & FX_LEFTRIGHTMIRROR) 
         {
            xPos += m_lpV2SpriteInfo->Header.shOffX2;
            yPos += m_lpV2SpriteInfo->Header.shOffY2;
         } 
         else 
         {
            xPos += m_lpV2SpriteInfo->Header.shOffX1;
            yPos += m_lpV2SpriteInfo->Header.shOffY1;
         }
      } 
   } 
   else 
   {
      xPos += m_lpV2SpriteInfo->Header.shOffX1;
      yPos += m_lpV2SpriteInfo->Header.shOffY1;
   }
   
   BOOL boOutline = FALSE;
   if (FX->dwFX & FX_OUTLINE)
      boOutline = TRUE;
   
   
   sourceRect.left = 0;
   sourceRect.right = m_lpV2SpriteInfo->Header.dwWidth;
   sourceRect.top = 0;
   sourceRect.bottom = m_lpV2SpriteInfo->Header.dwHeight;
   sourceRectOri = sourceRect;
   destRect.left = xPos;
   destRect.right = xPos + sourceRect.right;
   destRect.top = yPos;
   destRect.bottom = yPos + sourceRect.bottom;
   
   RECT *Clip = FX->lpClipRect;
   RECT *Wrap = FX->lpWrapRect;
   BOOL bDither = FX->dwFX & FX_DITHER;
   FullScreen = FX->dwFX & FX_FIT2SCREEN;
   RECT Source[4];
   RECT Dest[4];
   
   int LeftBorder, RightBorder, TopBorder, BottomBorder;
   int FX2 = 0;
   if (FX->dwFX & FX_LEFTRIGHTMIRROR)
      FX2 = 1;
   
   LPDIRECTDRAWSURFACE lpSpriteSurface = m_lpV2SpriteInfo->Data.lpDDSurface;
   int Format = 0;
   LPDIRECTDRAWSURFACE ToBlit = FX->lpDirectDrawSurface;

   if (!ToBlit)
      ToBlit = lpDXDirectDraw->GetBackBufferDirect();
   
   if (Clip) 
   {
      // Clip Border ?
      LeftBorder   = Clip->left;
      RightBorder  = Clip->right;
      TopBorder    = Clip->top;
      BottomBorder = Clip->bottom;
      
      if (destRect.left > RightBorder) 
         return V2SPRITE_OK;
      if (destRect.right > RightBorder) 
      {
         sourceRect.right  = (m_lpV2SpriteInfo->Header.dwWidth) - (destRect.right   - RightBorder);
         destRect  .right  = RightBorder;
      }
      if (destRect.top > BottomBorder) 
         return V2SPRITE_OK;
      if (destRect.bottom > BottomBorder) 
      {
         sourceRect.bottom = (m_lpV2SpriteInfo->Header.dwHeight) - (destRect.bottom - BottomBorder);
         destRect  .bottom = BottomBorder;
      }
      if (destRect.right < LeftBorder) 
         return V2SPRITE_OK;
      if (destRect.left < LeftBorder) 
      {
         sourceRect.left  = (LeftBorder - destRect.left);
         destRect  .left  = LeftBorder;
      }
      if (destRect.bottom < TopBorder) 
         return V2SPRITE_OK;
      if (destRect.top < TopBorder) 
      {
         sourceRect.top  = (TopBorder - destRect.top);
         destRect  .top  = TopBorder;
      }
   }
   
   // Nonstandard RAW effects may touch pixels outside their keyed mask.
   // Invalidate only the potentially affected rectangle; ordinary RAW
   // and wrapped blits below use their real source/color-key coverage.
   if(!Wrap && (FullScreen || bDither || boOutline || bSemiTrans || wTransOption>3 || Format!=0)) {
      RECT affected=destRect;
      if(FullScreen) {affected.left=affected.top=0;affected.right=affected.bottom=8192;}
      else if(boOutline) {--affected.left;++affected.right;}
      t5c::world_capture::FrameScope::TerrainUncertainWrite(ToBlit,affected);
   }
   if (!Wrap) t5c::bench_reference::Placement(m_strName,destRect,sourceRect,FX->dwFX);
   if (!Wrap && t5c::sprite_reference::Enabled() && t5c::sprite_reference::Door(m_strName,m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight))
       t5c::world_capture::FrameScope::ReferencePlacement(ToBlit,destRect,sourceRect,FX2==1,FX->dwFX);
   if (!Wrap && t5c::armor_reference::Enabled() && t5c::armor_reference::Index(m_strName.c_str())>=0)
       t5c::world_capture::FrameScope::ArmorPlacement(ToBlit,m_strName,m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,
           destRect,sourceRect,FX2==1,"RAW",!bSemiTrans && chAlphaLevel==255 && wTransOption<=3 && Format==0 &&
           (FX->dwFX & ~(FX_NOCORRECTION|FX_LEFTRIGHTMIRROR))==0 && Clip);
   if (Wrap) 
   {
      // Wrap Sprite around the Screen ?
      LeftBorder   = Wrap->left;
      RightBorder  = Wrap->right;
      TopBorder    = Wrap->top;
      BottomBorder = Wrap->bottom;
      
      memset(Dest,   0, sizeof(RECT)*4);
      memset(Source, 0, sizeof(RECT)*4);
      
      BOOL Adjust;
      // Out of Bound ?
      do 
      {
         Adjust = FALSE;
         if (destRect.left >= RightBorder) 
         {
            destRect.left  -= RightBorder;
            destRect.right -= RightBorder;
            Adjust = TRUE;
         }
         if (destRect.right < LeftBorder) 
         {
            destRect.left  += RightBorder;
            destRect.right += RightBorder;
            Adjust = TRUE;
         }
         
         if (destRect.top >= BottomBorder) 
         {
            destRect.top    -= BottomBorder;
            destRect.bottom -= BottomBorder;
            Adjust = TRUE;
         }
         if (destRect.bottom < TopBorder) 
         {
            destRect.top    += BottomBorder;
            destRect.bottom += BottomBorder;
            Adjust = TRUE;
         }
      } while (Adjust);
      
      if (destRect.left < LeftBorder) 
      {
         Dest[0].left  = Dest[2].left  = RightBorder + destRect.left;
         Dest[0].right = Dest[2].right = RightBorder;
         Dest[1].left  = Dest[3].left  = LeftBorder;
         Dest[1].right = Dest[3].right = destRect.right;
         
         Source[0].left  = Source[2].left  = sourceRect.left;
         Source[0].right = Source[2].right = sourceRect.left - destRect.left;
         Source[1].left  = Source[3].left  = Source[0].right;
         Source[1].right = Source[3].right = sourceRect.right;
      } 
      else if (destRect.right > RightBorder) 
      {
         Dest[0].left  = Dest[2].left  = destRect.left;
         Dest[0].right = Dest[2].right = RightBorder;
         Dest[1].left  = Dest[3].left  = LeftBorder;
         Dest[1].right = Dest[3].right = destRect.right - RightBorder;
         
         Source[0].left  = Source[2].left  = sourceRect.left;
         Source[0].right = Source[2].right = sourceRect.left+RightBorder-destRect.left;
         Source[1].left  = Source[3].left  = Source[0].right;
         Source[1].right = Source[3].right = sourceRect.right;
      } 
      else 
      {
         Dest[0].left  = destRect.left;
         Dest[0].right = destRect.right;
         Dest[2].left  = destRect.left;
         Dest[2].right = destRect.right;
         
         Source[0].left  = sourceRect.left;
         Source[0].right = sourceRect.right;
         Source[2].left  = sourceRect.left;
         Source[2].right = sourceRect.right;
      }
      
      if (destRect.top < TopBorder) 
      {
         Dest[0].top    = Dest[1].top    = BottomBorder + destRect.top;
         Dest[0].bottom = Dest[1].bottom = BottomBorder;
         Dest[2].top    = Dest[3].top    = TopBorder;
         Dest[2].bottom = Dest[3].bottom = destRect.bottom;
         
         Source[0].top    = Source[1].top    = sourceRect.top;
         Source[0].bottom = Source[1].bottom = sourceRect.top - destRect.top;
         Source[2].top    = Source[3].top    = Source[0].bottom;
         Source[2].bottom = Source[3].bottom = sourceRect.bottom;
      } 
      else if (destRect.bottom > BottomBorder) 
      {
         Dest[0].top    = Dest[1].top    = destRect.top;
         Dest[0].bottom = Dest[1].bottom = BottomBorder;
         Dest[2].top    = Dest[3].top    = TopBorder;
         Dest[2].bottom = Dest[3].bottom = destRect.bottom - BottomBorder;
         
         Source[0].top    = Source[1].top    = sourceRect.top;
         Source[0].bottom = Source[1].bottom = sourceRect.top+BottomBorder - destRect.top;
         Source[2].top    = Source[3].top    = Source[0].bottom;
         Source[2].bottom = Source[3].bottom = sourceRect.bottom;
      } 
      else 
      {
         Dest[0].top    = destRect.top;
         Dest[0].bottom = destRect.bottom;
         Dest[1].top    = destRect.top;
         Dest[1].bottom = destRect.bottom;
         
         Source[0].top    = sourceRect.top;
         Source[0].bottom = sourceRect.bottom;
         Source[1].top    = sourceRect.top;
         Source[1].bottom = sourceRect.bottom;
      }
      if (FX2 == 1) 
      {
         LPDIRECTDRAWSURFACE lpNewSurface;
         DDSURFACEDESC Sprite;
         LPDDCOLORKEY lpddColorKey;
         DDBLTFX DDBltFx;
         
         ZeroMemory(&Sprite, sizeof(Sprite));
         Sprite.dwSize            = sizeof(Sprite);
         Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
         Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
         Sprite.dwHeight          = m_lpV2SpriteInfo->Header.dwHeight;
         Sprite.dwWidth           = m_lpV2SpriteInfo->Header.dwWidth;
         
         DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite");
         
         lpddColorKey = new DDCOLORKEY;
         lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, lpddColorKey); 
         DXDErrorHandle(lpNewSurface->SetColorKey(DDCKEY_SRCBLT, lpddColorKey), "Draw Sprite 2");
         
         memset(&DDBltFx, 0, sizeof(DDBltFx));
         DDBltFx.dwSize = sizeof(DDBltFx);
         DDBltFx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
         
         const HRESULT mirrored = lpNewSurface->Blt(NULL, lpSpriteSurface, NULL, DDBLT_WAIT | DDBLT_DDFX, &DDBltFx);

         delete lpddColorKey;
         if (FAILED(mirrored)) {
             lpNewSurface->Release();
             return mirrored;
         }
         
         for (int i = 0; i < 4; i++) 
         {
            if (Format < 0) 
            {
               int Left   = Dest[i].left;
               int Right  = Dest[i].right;
               int Top    = Dest[i].top;
               int Bottom = Dest[i].bottom;
               Dest[i].left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
               Dest[i].right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) / 2) * 3) / 100
               Dest[i].top    = Top  + ((Bottom-Top)*(100+Format)/200); 
               Dest[i].bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
            }
            t5c::bench_reference::Placement(m_strName,Dest[i],Source[i],FX->dwFX);
            const HRESULT terrainBlt=ToBlit->Blt(&Dest[i], lpNewSurface, &Source[i], DDBLT_WAIT | (m_lpV2SpriteInfo->Header.ushTransparency ? DDBLT_KEYSRC : NULL), NULL);
            t5c::world_capture::FrameScope::TerrainRawWrite(ToBlit,lpNewSurface,Dest[i],Source[i],
                m_lpV2SpriteInfo->Header.ushTransparency!=0,terrainBlt,m_strName,
                m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,true);
         }
         
         lpNewSurface->Release();
      } 
      else 
      {
         for (int i = 0; i < 4; i++) 
         {
            if (Format < 0) 
            {
               int Left   = Dest[i].left;
               int Right  = Dest[i].right;
               int Top    = Dest[i].top;
               int Bottom = Dest[i].bottom;
               Dest[i].left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
               Dest[i].right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) / 2) * 3) / 100
               Dest[i].top    = Top  + ((Bottom-Top)*(100+Format)/200); 
               Dest[i].bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
            }
            
            t5c::bench_reference::Placement(m_strName,Dest[i],Source[i],FX->dwFX);
            const HRESULT terrainBlt=ToBlit->Blt(&Dest[i], lpSpriteSurface, &Source[i], DDBLT_WAIT | (m_lpV2SpriteInfo->Header.ushTransparency ? DDBLT_KEYSRC : NULL), NULL);
            t5c::world_capture::FrameScope::TerrainRawWrite(ToBlit,lpSpriteSurface,Dest[i],Source[i],
                m_lpV2SpriteInfo->Header.ushTransparency!=0,terrainBlt,m_strName,
                m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,false);
         } 
      }
      
   } 
   else 
   {
      if (FX2 == 1) 
      {
         LPDIRECTDRAWSURFACE lpNewSurface;
         DDSURFACEDESC Sprite;
         LPDDCOLORKEY lpddColorKey;
         DDBLTFX DDBltFx;
         
         ZeroMemory(&Sprite, sizeof(Sprite));
         Sprite.dwSize            = sizeof(Sprite);
         Sprite.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
         Sprite.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
         Sprite.dwHeight          = m_lpV2SpriteInfo->Header.dwHeight;
         Sprite.dwWidth           = m_lpV2SpriteInfo->Header.dwWidth;
         
         DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");
         
         lpddColorKey = new DDCOLORKEY;
         lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, lpddColorKey); 
         
         DXDErrorHandle(lpNewSurface->SetColorKey(DDCKEY_SRCBLT, lpddColorKey), "Draw Sprite 4");
         
         memset(&DDBltFx, 0, sizeof(DDBltFx));
         DDBltFx.dwSize = sizeof(DDBltFx);
         DDBltFx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
         
         const HRESULT mirrored = lpNewSurface->Blt(NULL, lpSpriteSurface, NULL, DDBLT_WAIT | DDBLT_DDFX, &DDBltFx);

         delete lpddColorKey;
         if (FAILED(mirrored)) {
             lpNewSurface->Release();
             return mirrored;
         }
         
         if (Format < 0) 
         {
            int Left   = destRect.left;
            int Right  = destRect.right;
            int Top    = destRect.top;
            int Bottom = destRect.bottom;
            destRect.left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
            destRect.right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) / 2) * 3) / 100
            destRect.top    = Top  + ((Bottom-Top)*(100+Format)/200); 
            destRect.bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
         }
         if (Format < 0)
         {
            ToBlit->Blt(&destRect, lpNewSurface, &sourceRect, DDBLT_WAIT | (m_lpV2SpriteInfo->Header.ushTransparency ? DDBLT_KEYSRC : NULL), NULL);
         }
         else if(wTransOption == 5)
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
            if(Sprite.dwWidth >0 && Sprite.dwHeight>0)
            {
               
               DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");
               
               
               RECT destRectTmp;
               destRectTmp.left   = 0;
               destRectTmp.top    = 0;
               destRectTmp.right  = destRect.right -destRect.left;
               destRectTmp.bottom = destRect.bottom-destRect.top;
               //lpNewSurface->BltFast(0,0, ToBlit, &destRect, DDBLTFAST_WAIT);
               // Glow reads the background: do not use an uninitialized work surface.
               DDCOLORKEY glowKey = {};
               glowKey.dwColorSpaceLowValue = 65535;
               const bool glowDrawn = SUCCEEDED(lpNewSurface->Blt(NULL, ToBlit,&destRect, DDBLT_WAIT | DDBLT_DDFX, &DDBltFx)) &&
                  (!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &glowKey))) &&
                  SUCCEEDED(TransAlphaGlow(m_lpV2SpriteInfo->Data.lpDDSurface,lpNewSurface,0,0,0,0, sourceRect, glowKey.dwColorSpaceLowValue,16,0));
               if (glowDrawn)
                  ToBlit->Blt(&destRect, lpNewSurface, &destRectTmp, DDBLT_WAIT | DDBLT_DDFX, &DDBltFx);
               lpNewSurface->Release();
            }
         }
         else if(wTransOption == 6)
         {
            LPDIRECTDRAWSURFACE lpNewSurface2;
            DDSURFACEDESC Sprite2;
            
            //Construit un sprite temporaire, on blit la zone du back dans ce sprite...
            ZeroMemory(&Sprite2, sizeof(Sprite2));
            Sprite2.dwSize            = sizeof(Sprite2);
            Sprite2.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
            Sprite2.ddsCaps.dwCaps    = DDSCAPS_SYSTEMMEMORY;
            Sprite2.dwHeight          = destRect.bottom-destRect.top;
            Sprite2.dwWidth           = destRect.right -destRect.left;

            if(Sprite2.dwWidth >0 && Sprite2.dwHeight>0)
            {
               DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite2, &lpNewSurface2, NULL), "Draw Sprite 5");
               RECT destRectTmp;
               destRectTmp.left   = 0;
               destRectTmp.top    = 0;
               destRectTmp.right  = destRect.right -destRect.left;
               destRectTmp.bottom = destRect.bottom-destRect.top;
               // Glow reads the background: do not use an uninitialized work surface.
               DDCOLORKEY glowKey = {};
               glowKey.dwColorSpaceLowValue = 65535;
               const bool glowDrawn = SUCCEEDED(lpNewSurface2->BltFast(0,0, ToBlit, &destRect, DDBLTFAST_WAIT)) &&
                  (!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &glowKey))) &&
                  SUCCEEDED(TransAlphaGlow(lpNewSurface,lpNewSurface2,0,0,0,0, sourceRect, glowKey.dwColorSpaceLowValue,16,2));
               if (glowDrawn)
                  ToBlit->BltFast(destRect.left, destRect.top, lpNewSurface2, &destRectTmp, DDBLTFAST_WAIT);

               //////////////////////////
               if(glowDrawn && boOutline)
               {
                  DDCOLORKEY ddColorKey = {65535,65535};
                  lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &ddColorKey);
                  t5c::render::DrawLockedSpriteContourRgb565(lpNewSurface, ToBlit, sourceRect, destRect,
                     ddColorKey.dwColorSpaceLowValue, (WORD)FX->dwOutlineColor, t5c::render::SpriteContourMode::OutlineOnly);
               }
               //////////////////////////
               lpNewSurface2->Release();
            }
         }
         else
         {
            // The old mirrored RAW branch ignored dither / explicit alpha.
            // Apply the same existing blend to verified HD assets, once.
            if((bDither || (wTransOption==3 && bSemiTrans && chAlphaLevel<255)) && wTransOption<=3 &&
               Clip && !Wrap && t5c::world_capture::FrameScope::HasHdRaw(ToBlit,m_strName,
               m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight)) {
               DDCOLORKEY k={65535,65535};
               if(!wTransOption || SUCCEEDED(lpNewSurface->GetColorKey(DDCKEY_SRCBLT,&k))) {
                  const WORD alpha=bDither?140:chAlphaLevel;
                  t5c::world_capture::FrameScope::HdRawDraw(ToBlit,lpNewSurface,destRect,sourceRect,true,
                     k.dwColorSpaceLowValue,k.dwColorSpaceLowValue,m_strName,m_lpV2SpriteInfo->Header.dwWidth,
                     m_lpV2SpriteInfo->Header.dwHeight,true,false,alpha,
                     [&]() {return t5c::render::BlendLockedSpriteRgb565(lpNewSurface,ToBlit,destRect.left,destRect.top,
                        sourceRect,alpha,k.dwColorSpaceLowValue,16);});
                  lpNewSurface->Release();
                  return V2SPRITE_OK;
               }
            }
            if(boOutline)
            {
               DDCOLORKEY ddColorKey = {65535,65535};
               lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &ddColorKey);
               auto drawOutline=[&]() {return t5c::render::DrawLockedSpriteContourRgb565(lpNewSurface, ToBlit, sourceRect, destRect,
                  ddColorKey.dwColorSpaceLowValue, (WORD)FX->dwOutlineColor, t5c::render::SpriteContourMode::CopyAndOutline);};
               if(wTransOption<=3 && Clip && !Wrap && t5c::world_capture::FrameScope::HasHdRaw(ToBlit,m_strName,
                  m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight))
                  t5c::world_capture::FrameScope::HdRawDraw(ToBlit,lpNewSurface,destRect,sourceRect,true,
                     ddColorKey.dwColorSpaceLowValue,ddColorKey.dwColorSpaceLowValue,m_strName,
                     m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,true,true,255,drawOutline);
               else drawOutline();
            }
            else
               // The packed source is already mirrored; only the original HD asset
               // needs the mirror metadata. Clipping is in mirrored draw order.
               t5c::world_capture::FrameScope::RawBlt(ToBlit,lpNewSurface,destRect,sourceRect,
                  m_lpV2SpriteInfo->Header.ushTransparency!=0,
                  !bSemiTrans && chAlphaLevel==255 && wTransOption<=3 && Format==0 &&
                  (FX->dwFX & ~(FX_NOCORRECTION|FX_LEFTRIGHTMIRROR))==0 && Clip && !Wrap,m_strName,
                  m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,true);
         }
         lpNewSurface->Release();
      } 
      else  
      {
         if (FullScreen) 
         {
            ToBlit->Blt(NULL, lpSpriteSurface, &sourceRect, DDBLT_WAIT | (m_lpV2SpriteInfo->Header.ushTransparency ? DDBLT_KEYSRC : NULL), NULL);
         } 
         else 
         {
            
            if (Format < 0) 
            {
               int Left   = destRect.left;
               int Right  = destRect.right;
               int Top    = destRect.top;
               int Bottom = destRect.bottom;
               destRect.left   = Left + ((Right-Left)*(100+Format)/200); // ((100 - format) / 2) / 100
               destRect.right  = Left + ((Right-Left)*(100+Format)*3/200); // (((100 - format) / 2) * 3) / 100
               destRect.top    = Top  + ((Bottom-Top)*(100+Format)/200); 
               destRect.bottom = Top  + ((Bottom-Top)*(100+Format)*3/200);
            }
            if (Format < 0) 
            {
               ToBlit->Blt(&destRect, lpSpriteSurface, &sourceRect, DDBLT_WAIT | (m_lpV2SpriteInfo->Header.ushTransparency ? DDBLT_KEYSRC : NULL), NULL);
            } 
            else 
            {
               if (bDither) 
               {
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

                     if(Sprite.dwWidth >0 && Sprite.dwHeight>0)
                     {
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
                           DDCOLORKEY ddColorKey = {};
                           ddColorKey.dwColorSpaceLowValue = 65535;
                           if ((!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &ddColorKey))) &&
                               SUCCEEDED(TransAlphaImproved(m_lpV2SpriteInfo->Data.lpDDSurface, lpNewSurface, 0,0,0,0, sourceRect, 140, ddColorKey.dwColorSpaceLowValue, 16)))
                           {
                              auto drawBlend=[&]() {return ToBlit->BltFast(destRect.left,destRect.top,lpNewSurface,&destRectTmp,DDBLTFAST_WAIT);};
                              if(Clip && !Wrap && t5c::world_capture::FrameScope::HasHdRaw(ToBlit,m_strName,
                                 m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight))
                                 t5c::world_capture::FrameScope::HdRawDraw(ToBlit,lpSpriteSurface,destRect,sourceRect,true,
                                    ddColorKey.dwColorSpaceLowValue,ddColorKey.dwColorSpaceLowValue,m_strName,
                                    m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,false,false,140,drawBlend);
                              else drawBlend();
                           }
                        }

                        lpNewSurface->Release();
                     }
                  }
               }
               else if(wTransOption == 3 && chAlphaLevel <255 && bSemiTrans)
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
                  if(Sprite.dwWidth >0 && Sprite.dwHeight>0)
                  {
                           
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
                        DDCOLORKEY ddColorKey = {};
                        ddColorKey.dwColorSpaceLowValue = 65535;
                        if ((!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &ddColorKey))) &&
                            SUCCEEDED(TransAlphaImproved(m_lpV2SpriteInfo->Data.lpDDSurface, lpNewSurface, 0,0,0,0, sourceRect, chAlphaLevel, ddColorKey.dwColorSpaceLowValue, 16)))
                        {
                           if(Clip && !Wrap && t5c::world_capture::FrameScope::HasHdRaw(ToBlit,m_strName,
                              m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight))
                              t5c::world_capture::FrameScope::HdRawDraw(ToBlit,lpSpriteSurface,destRect,sourceRect,true,
                                 ddColorKey.dwColorSpaceLowValue,ddColorKey.dwColorSpaceLowValue,m_strName,
                                 m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,false,false,chAlphaLevel,
                                 [&]() {return ToBlit->BltFast(destRect.left,destRect.top,lpNewSurface,&destRectTmp,DDBLTFAST_WAIT);});
                           else t5c::world_capture::FrameScope::SoftShadowBlt(ToBlit,lpNewSurface,lpSpriteSurface,destRect,destRectTmp,sourceRect,chAlphaLevel,ddColorKey.dwColorSpaceLowValue,m_strName);
                        }
                     }

                     lpNewSurface->Release();
                  }
               }
               else if(wTransOption == 4)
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
                  if(Sprite.dwWidth >0 && Sprite.dwHeight>0)
                  {
         
                     DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");
         

                     RECT destRectTmp;
                     destRectTmp.left   = 0;
                     destRectTmp.top    = 0;
                     destRectTmp.right  = destRect.right -destRect.left;
                     destRectTmp.bottom = destRect.bottom-destRect.top;
                     // Glow reads the background: do not use an uninitialized work surface.
                     DDCOLORKEY glowKey = {};
                     glowKey.dwColorSpaceLowValue = 65535;
                     const bool glowDrawn = SUCCEEDED(lpNewSurface->BltFast(0,0, ToBlit, &destRect, DDBLTFAST_WAIT)) &&
                        (!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &glowKey))) &&
                        SUCCEEDED(TransAlphaGlow(m_lpV2SpriteInfo->Data.lpDDSurface,lpNewSurface,0,0,0,0, sourceRect, glowKey.dwColorSpaceLowValue,16,0));
                     if (glowDrawn)
                        ToBlit->BltFast(destRect.left, destRect.top, lpNewSurface, &destRectTmp, DDBLTFAST_WAIT);
                     lpNewSurface->Release();
                  }
               }
               else if(wTransOption == 5)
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
                  if(Sprite.dwWidth >0 && Sprite.dwHeight>0)
                  {
         
                     DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");
         

                     RECT destRectTmp;
                     destRectTmp.left   = 0;
                     destRectTmp.top    = 0;
                     destRectTmp.right  = destRect.right -destRect.left;
                     destRectTmp.bottom = destRect.bottom-destRect.top;
                     // Glow reads the background: do not use an uninitialized work surface.
                     DDCOLORKEY glowKey = {};
                     glowKey.dwColorSpaceLowValue = 65535;
                     const bool glowDrawn = SUCCEEDED(lpNewSurface->BltFast(0,0, ToBlit, &destRect, DDBLTFAST_WAIT)) &&
                        (!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &glowKey))) &&
                        SUCCEEDED(TransAlphaGlow(m_lpV2SpriteInfo->Data.lpDDSurface,lpNewSurface,0,0,0,0, sourceRect, glowKey.dwColorSpaceLowValue,16,0));
                     if (glowDrawn)
                        ToBlit->BltFast(destRect.left, destRect.top, lpNewSurface, &destRectTmp, DDBLTFAST_WAIT);
                     lpNewSurface->Release();
                  }
               }
               else if(wTransOption == 6)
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

                  if(Sprite.dwWidth >0 && Sprite.dwHeight>0)
                  {
                     DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");

                     RECT destRectTmp;
                     destRectTmp.left   = 0;
                     destRectTmp.top    = 0;
                     destRectTmp.right  = destRect.right -destRect.left;
                     destRectTmp.bottom = destRect.bottom-destRect.top;
                     // Glow reads the background: do not use an uninitialized work surface.
                     DDCOLORKEY glowKey = {};
                     glowKey.dwColorSpaceLowValue = 65535;
                     const bool glowDrawn = SUCCEEDED(lpNewSurface->BltFast(0,0, ToBlit, &destRect, DDBLTFAST_WAIT)) &&
                        (!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &glowKey))) &&
                        SUCCEEDED(TransAlphaGlow(m_lpV2SpriteInfo->Data.lpDDSurface,lpNewSurface,0,0,0,0, sourceRect, glowKey.dwColorSpaceLowValue,16,2));
                     if (glowDrawn)
                        ToBlit->BltFast(destRect.left, destRect.top, lpNewSurface, &destRectTmp, DDBLTFAST_WAIT);

                     if(glowDrawn && boOutline)
                     {
                        DDCOLORKEY ddColorKey = {65535,65535};
                        lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &ddColorKey);
                        t5c::render::DrawLockedSpriteContourRgb565(lpSpriteSurface, ToBlit, sourceRect, destRect,
                           ddColorKey.dwColorSpaceLowValue, (WORD)FX->dwOutlineColor, t5c::render::SpriteContourMode::OutlineOnly);
                     }
                     lpNewSurface->Release();
                  }
               }
               else if(wTransOption == 7)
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

                  if(Sprite.dwWidth >0 && Sprite.dwHeight>0)
                  {
                     DXDErrorHandle(lpDXDirectDraw->CreateGameSurface(&Sprite, &lpNewSurface, NULL), "Draw Sprite 3");

                     RECT destRectTmp;
                     destRectTmp.left   = 0;
                     destRectTmp.top    = 0;
                     destRectTmp.right  = destRect.right -destRect.left;
                     destRectTmp.bottom = destRect.bottom-destRect.top;
                     // Glow reads the background: do not use an uninitialized work surface.
                     DDCOLORKEY glowKey = {};
                     glowKey.dwColorSpaceLowValue = 65535;
                     const bool glowDrawn = SUCCEEDED(lpNewSurface->BltFast(0,0, ToBlit, &destRect, DDBLTFAST_WAIT)) &&
                        (!m_lpV2SpriteInfo->Header.ushTransparency || SUCCEEDED(lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &glowKey))) &&
                        SUCCEEDED(TransAlphaGlow(m_lpV2SpriteInfo->Data.lpDDSurface,lpNewSurface,0,0,0,0, sourceRect, glowKey.dwColorSpaceLowValue,16,2,OVERLAP));
                     if (glowDrawn)
                        ToBlit->BltFast(destRect.left, destRect.top, lpNewSurface, &destRectTmp, DDBLTFAST_WAIT);

                     lpNewSurface->Release();
                  }
               }
               else if(wTransOption == 8)
               {
                  DDCOLORKEY ddColorKey = {65535,65535};
                  lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &ddColorKey);
                  t5c::render::DrawLockedSpriteContourRgb565(lpSpriteSurface, ToBlit, sourceRect, destRect,
                     ddColorKey.dwColorSpaceLowValue, 0, t5c::render::SpriteContourMode::EraseKey);
               }
               else  
               {
                  if(boOutline)
                  {
                     DDCOLORKEY ddColorKey = {65535,65535};
                     lpSpriteSurface->GetColorKey(DDCKEY_SRCBLT, &ddColorKey);
                     auto drawOutline=[&]() {return t5c::render::DrawLockedSpriteContourRgb565(lpSpriteSurface, ToBlit, sourceRect, destRect,
                        ddColorKey.dwColorSpaceLowValue, (WORD)FX->dwOutlineColor, t5c::render::SpriteContourMode::CopyAndOutline);};
                     if(wTransOption<=3 && Clip && !Wrap && t5c::world_capture::FrameScope::HasHdRaw(ToBlit,m_strName,
                        m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight))
                        t5c::world_capture::FrameScope::HdRawDraw(ToBlit,lpSpriteSurface,destRect,sourceRect,true,
                           ddColorKey.dwColorSpaceLowValue,ddColorKey.dwColorSpaceLowValue,m_strName,
                           m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight,false,true,255,drawOutline);
                     else drawOutline();
                  }
                  else
                     t5c::world_capture::FrameScope::RawBlt(ToBlit,lpSpriteSurface,destRect,sourceRect,
                        m_lpV2SpriteInfo->Header.ushTransparency!=0,
                        !bSemiTrans && chAlphaLevel==255 && wTransOption<=3 &&
                        (FX->dwFX & ~FX_NOCORRECTION)==0 && Clip && !Wrap,m_strName,
                        m_lpV2SpriteInfo->Header.dwWidth,m_lpV2SpriteInfo->Header.dwHeight);
               }
            } 
         }
      }	
   }
   return V2SPRITE_OK;
}

/**********************************************************************************
 * Draw a NO COLOR KEY Sprite to a Surface Memory. 
 *
 * @PARAM xPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM yPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM FX This specifed any special behavior when rendering the sprite. Please 
 * refer to V2SPRITEFX for more information about this parameters.
 *
 * @REMARK Here is how to decompress the NCK sprite format. The NCK format is a 
 * palettize format, and it is a chunck base graphic model. Each chucnk have the 
 * current format and there must be at least 1 chunck per sprite. 
 * The philosophy behind the NCK format is to jump over the transparency specified 
 * by the color key. 
 * 
 * <b>WORD</b>     Position offset, absolute value from the starting horizontal 
 * position of the sprite. 
 * <b>BYTE</b>     Number of DWORD blocks in the data chunck. 
 * <b>BYTE</b>     Remaining byte in non-aligned data chunck. 
 * <b>BYTE</b>     This is flag specifing the type of the chunck. There is currently
 * two types of chuncks. The first one is a NCK_DISPLAY chucnk and the other is a 
 * NCK_SHADOW chunck. Each chunck as a dirrent behavior and format. 
 * 
 * Here is the following chunck format for a NCK_DISPLAY chunck. Its function is to 
 * display graphic to the screen. Information in the buffer will be parse thru a palette
 * before being rendered to the Surface. 
 * <b>DATA</b>     Buffer of size ( 'Number of DWORD' * sizeof( DWORD ) + 
 * 'Remaining bytes' ) BYTEs. 
 * <b>BYTE</b>     This is the type of the next block. It may be a NCK_BREAK, 
 * meaning that this was the last chunck in the sprite. A NCK_SAME_LINE, meaning
 * that the next chunck information is on the same vertical line or a NCK_NEXT_LINE
 * meaning that the information is on the next vertical line. 
 *
 * @RETURN Return value, a non zero value means an error have occured. Return 
 * value will be V2SPRITE_OK if everything worked fine, or ERR_FORMATNOTHANDLE if the 
 * V2SPRITE format is not handled.
 //*********************************************************************************/
HRESULT CV2Sprite::DrawNCKNormalSprite(LONG xPos,LONG yPos,LPV2SPRITEFX FX)
{
   /*if( !g_App.isFocus() && !Custom.gWindowed)//BLBL Freeze test
   {
      return V2SPRITE_OK;
   }*/
   
   // Clipping Variable
   long          wClipXl = 0;     // X left   Clipping Value.
   long          wClipXr = 65536;     // X right  Clipping Value.
   long          wClipYt = 0;     // Y top    Clipping Value.
   long          wClipYb = 65536;    // Y bottom Clipping Value.
   // NonBackgroundSurface
   LPDIRECTDRAWSURFACE lpDirectDrawSurface = lpDXDirectDraw->GetBackBufferDirect();
   // General FX
   BOOL boOutline = FALSE;
   BOOL boInvisible = FALSE;
   
   RECT sourceRect, destRect;
   
   // Applying Corection
   if (FX) 
   {
      if (!(FX->dwFX & FX_NOCORRECTION)) 
      {
         xPos += m_lpV2SpriteInfo->Header.shOffX1;
         yPos += m_lpV2SpriteInfo->Header.shOffY1;
      }
   } 
   else 
   {
      xPos += m_lpV2SpriteInfo->Header.shOffX1;
      yPos += m_lpV2SpriteInfo->Header.shOffY1;
   }
   
   sourceRect.left = 0;
   sourceRect.right = m_lpV2SpriteInfo->Header.dwWidth;
   sourceRect.top = 0;
   sourceRect.bottom = m_lpV2SpriteInfo->Header.dwHeight;
   
   destRect.left = xPos;
   destRect.right = xPos + sourceRect.right;
   destRect.top = yPos;
   destRect.bottom = yPos + sourceRect.bottom;
   
   // Do FX
   if (FX) 
   {
      if (FX->lpClipRect) 
      {
         // Clipping FX ?
         long lLeftBorder   = FX->lpClipRect->left;
         long lRightBorder  = FX->lpClipRect->right;
         long lTopBorder    = FX->lpClipRect->top;
         long lBottomBorder = FX->lpClipRect->bottom;
         
         WORD wWidth  = m_lpV2SpriteInfo->Header.dwWidth;
         WORD wHeight = m_lpV2SpriteInfo->Header.dwHeight;
         
         // Out of the Clipping Border.
         if (xPos > lRightBorder)         
            return V2SPRITE_OK;
         if (yPos > lBottomBorder)        
            return V2SPRITE_OK;
         if (xPos + wWidth < lLeftBorder) 
            return V2SPRITE_OK;
         if (yPos + wHeight < lTopBorder) 
            return V2SPRITE_OK;
         
         
         if (xPos < lLeftBorder)  // Clipping ?
         {
            // Do we clip on the left ?
            wClipXl = lLeftBorder - xPos;
            xPos    = lLeftBorder;
            sourceRect.left  = (lLeftBorder - destRect.left);
            destRect  .left  = lLeftBorder;
         }
         
         if (xPos + wWidth > lRightBorder) 
         {
            // Do we clip on the right ?
            wClipXr = lRightBorder-xPos+wClipXl;
            sourceRect.right  = (m_lpV2SpriteInfo->Header.dwWidth) - (destRect.right   - lRightBorder);
            destRect  .right  = lRightBorder;
         }
         
         if (yPos < lTopBorder) 
         {
            // Do we clip on the top ?
            wClipYt = lTopBorder;
            sourceRect.top  = (lTopBorder - destRect.top);
            destRect  .top  = lTopBorder;
         }
         
         if (yPos + wHeight > lBottomBorder) 
         {
            // Do we clip on the bottom ?
            wClipYb = lBottomBorder;
            sourceRect.bottom = (m_lpV2SpriteInfo->Header.dwHeight) - (destRect.bottom - lBottomBorder);
            destRect  .bottom = lBottomBorder;
         }
      }
      
      if (FX->lpDirectDrawSurface) 
      {
         // Non Background Surface ?
         lpDirectDrawSurface = FX->lpDirectDrawSurface;
      }
      
      if (FX->dwFX & FX_OUTLINE)
         boOutline = TRUE;
      
      if (FX->lpWrapRect) 
      {
         // Wrap Sprite around the Screen ?
         long LeftBorder   = FX->lpWrapRect->left;
         long RightBorder  = FX->lpWrapRect->right;
         long TopBorder    = FX->lpWrapRect->top;
         long BottomBorder = FX->lpWrapRect->bottom;
         
         WORD wWidth  = m_lpV2SpriteInfo->Header.dwWidth;
         WORD wHeight = m_lpV2SpriteInfo->Header.dwHeight;
         
         RECT Dest[4];
         RECT Source[4];
         
         memset(Dest,   0, sizeof(RECT)*4);
         memset(Source, 0, sizeof(RECT)*4);
         
         BOOL Adjust;
         // Out of Bound ?
         do 
         {
            Adjust = FALSE;
            if (destRect.left >= RightBorder) 
            {
               destRect.left  -= RightBorder;
               destRect.right -= RightBorder;
               Adjust = TRUE;
            }
            if (destRect.left < LeftBorder) 
            {
               destRect.left  += RightBorder;
               destRect.right += RightBorder;
               Adjust = TRUE;
            }
            if (destRect.top >= BottomBorder) 
            {
               destRect.top    -= BottomBorder;
               destRect.bottom -= BottomBorder;
               Adjust = TRUE;
            }
            if (destRect.top < TopBorder) 
            {
               destRect.top    += BottomBorder;
               destRect.bottom += BottomBorder;
               Adjust = TRUE;
            }
         } while (Adjust);
         
         if (destRect.left < LeftBorder) 
         {
            Dest[0].left  = Dest[2].left  = RightBorder + destRect.left;
            Dest[0].right = Dest[2].right = RightBorder;
            Dest[1].left  = Dest[3].left  = LeftBorder;
            Dest[1].right = Dest[3].right = destRect.right;
            
            Source[0].left  = Source[2].left  = sourceRect.left;
            Source[0].right = Source[2].right = sourceRect.left - destRect.left;
            Source[1].left  = Source[3].left  = Source[0].right;
            Source[1].right = Source[3].right = sourceRect.right;
         } 
         else if (destRect.right > RightBorder) 
         {
            Dest[0].left  = Dest[2].left  = destRect.left;
            Dest[0].right = Dest[2].right = RightBorder;
            Dest[1].left  = Dest[3].left  = LeftBorder;
            Dest[1].right = Dest[3].right = destRect.right - RightBorder;
            
            Source[0].left  = Source[2].left  = sourceRect.left;
            Source[0].right = Source[2].right = sourceRect.left+RightBorder-destRect.left;
            Source[1].left  = Source[3].left  = Source[0].right;
            Source[1].right = Source[3].right = sourceRect.right;
         } 
         else 
         {
            Dest[0].left  = destRect.left;
            Dest[0].right = destRect.right;
            Dest[2].left  = destRect.left;
            Dest[2].right = destRect.right;
            
            Source[0].left  = sourceRect.left;
            Source[0].right = sourceRect.right;
            Source[2].left  = sourceRect.left;
            Source[2].right = sourceRect.right;
         }
         
         if (destRect.top < TopBorder) 
         {
            Dest[0].top    = Dest[1].top    = BottomBorder + destRect.top;
            Dest[0].bottom = Dest[1].bottom = BottomBorder;
            Dest[2].top    = Dest[3].top    = TopBorder;
            Dest[2].bottom = Dest[3].bottom = destRect.bottom;
            
            Source[0].top    = Source[1].top    = sourceRect.top;
            Source[0].bottom = Source[1].bottom = sourceRect.top - destRect.top;
            Source[2].top    = Source[3].top    = Source[0].bottom;
            Source[2].bottom = Source[3].bottom = sourceRect.bottom;
         } 
         else if (destRect.bottom > BottomBorder) 
         {
            Dest[0].top    = Dest[1].top    = destRect.top;
            Dest[0].bottom = Dest[1].bottom = BottomBorder;
            Dest[2].top    = Dest[3].top    = TopBorder;
            Dest[2].bottom = Dest[3].bottom = destRect.bottom - BottomBorder;
            
            Source[0].top    = Source[1].top    = sourceRect.top;
            Source[0].bottom = Source[1].bottom = sourceRect.top+BottomBorder - destRect.top;
            Source[2].top    = Source[3].top    = Source[0].bottom;
            Source[2].bottom = Source[3].bottom = sourceRect.bottom;
         } 
         else 
         {
            Dest[0].top    = destRect.top;
            Dest[0].bottom = destRect.bottom;
            Dest[1].top    = destRect.top;
            Dest[1].bottom = destRect.bottom;
            
            Source[0].top    = sourceRect.top;
            Source[0].bottom = sourceRect.bottom;
            Source[1].top    = sourceRect.top;
            Source[1].bottom = sourceRect.bottom;
         }
         
         V2SPRITEFX SpriteFX;
         ZeroMemory(&SpriteFX, sizeof(V2SPRITEFX));
         SpriteFX.lpDirectDrawSurface = FX->lpDirectDrawSurface;
         SpriteFX.dwFX = FX_NOCORRECTION;
         
         SpriteFX.lpClipRect = &Dest[0];
         DrawNCKNormalSprite(Dest[0].left - Source[0].left, Dest[0].top - Source[0].top, &SpriteFX);
         SpriteFX.lpClipRect = &Dest[1];
         DrawNCKNormalSprite(Dest[1].left - Source[1].left, Dest[1].top - Source[1].top, &SpriteFX);
         SpriteFX.lpClipRect = &Dest[2];
         DrawNCKNormalSprite(Dest[2].left - Source[2].left, Dest[2].top - Source[2].top, &SpriteFX);
         SpriteFX.lpClipRect = &Dest[3];
         DrawNCKNormalSprite(Dest[3].left - Source[3].left, Dest[3].top - Source[3].top, &SpriteFX);
         
         return V2SPRITE_OK;
      }
      
      if (FX->dwFX & FX_NODRAW) {
         
         boInvisible = TRUE;
      }
      
   } // End FX
   
   
   t5c::bench_reference::Placement(m_strName,destRect,sourceRect,FX?FX->dwFX:0);
   const NckDrawParams params = {
      static_cast<int32_t>(xPos), static_cast<int32_t>(yPos),
      static_cast<int32_t>(wClipXl), static_cast<int32_t>(wClipXr),
      static_cast<int32_t>(wClipYt), static_cast<int32_t>(wClipYb),
      m_lpV2SpriteInfo->Header.dwHeight,
      (boOutline ? NckOutline : 0u) | (boInvisible ? NckInvisible : 0u) |
         (OVERLAP ? NckOverlap : 0u),
      boOutline ? static_cast<uint32_t>(FX->dwOutlineColor) : 0u,
      {lpDXDirectDraw->bRDown, lpDXDirectDraw->bGDown, lpDXDirectDraw->bBDown},
      {lpDXDirectDraw->bRUp, lpDXDirectDraw->bGUp, lpDXDirectDraw->bBUp}
   };
   return t5c::world_capture::FrameScope::NckDraw(lpDirectDrawSurface,
      m_lpV2SpriteInfo->Data.lpbChunck, m_lpV2SpriteInfo->Header.dwDataUnpack,
      m_pRefDataPal, params,m_strName,m_lpV2SpriteInfo->Header.dwWidth);
}

/**********************************************************************************
 * Draw a NO COLOR KEY Sprite to a Surface Memory but reversed. 
 *
 * @PARAM yPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM xPos This is the position where the sprite will be rendered in the
 * Target Surface. This is compatible with basic graphic programming.
 *
 * @PARAM FX This specifed any special behavior when rendering the sprite. Please 
 * refer to V2SPRITEFX for more information about this parameters.
 *
 * @REMARK Here is how to decompress the NCK sprite format. The NCK format is a
 * palettize format, and it is a chunck base graphic model. Each chucnk have the
 * current format and there must be at least 1 chunck per sprite.
 * The philosophy behind the NCK format is to jump over the transparency specified
 * by the color key.
 * <b>WORD</b>     Position offset, absolute value from the starting horizontal
 * position of the sprite.
 * <b>BYTE</b>     Number of DWORD blocks in the data chunck.
 * <b>BYTE</b>     Remaining byte in non-aligned data chunck.
 * <b>BYTE</b>     This is flag specifing the type of the chunck. There is currently
 * two types of chuncks. The first one is a NCK_DISPLAY chucnk and the other is a
 * NCK_SHADOW chunck. Each chunck as a dirrent behavior and format.
 *
 * Here is the following chunck format for a NCK_DISPLAY chunck. Its function is to
 * display graphic to the screen. Information in the buffer will be parse thru a palette
 * before being rendered to the Surface.
 * <b>DATA</b>     Buffer of size ( 'Number of DWORD' * sizeof( DWORD ) +
 * 'Remaining bytes' ) BYTEs.
 * <b>BYTE</b>     This is the type of the next block. It may be a NCK_BREAK,
 * meaning that this was the last chunck in the sprite. A NCK_SAME_LINE, meaning
 * that the next chunck information is on the same vertical line or a NCK_NEXT_LINE
 * meaning that the information is on the next vertical line.
 *
 * Here is the following chunck format for a NCK_SHADOW chunck. Its function is to
 * display a dithered black line of a variable lenght. This is used to make Shadow in
 * T4C. The size is specifed by the following formula:
 * 'Number of DWORD' * sizeof( DWORD ) +  Remaining bytes'
 * <b>BYTE</b>     This is the type of the next block. It may be a NCK_BREAK,
 * meaning that this was the last chunck in the sprite. A NCK_SAME_LINE, meaning
 * that the next chunck information is on the same vertical line or a NCK_NEXT_LINE
 * meaning that the information is on the next vertical line.
 *
 * @WARNING NCK_SHADOW is not supported in the Reverse version of NCK. This wasn't
 * implemented because reverse shadow in not needed in T4C. To keep a consistency
 * shadow all are in the same direction and reversing a shadow would break that
 * consistency.
 *
 * @RETURN Return value, a non zero value means an error have occured. Return 
 * value will be V2SPRITE_OK if everything worked fine, or ERR_FORMATNOTHANDLE if the 
 * V2SPRITE format is not handled.
 //*********************************************************************************/
HRESULT CV2Sprite::DrawNCKMirrorSprite(LONG xPos,LONG yPos,LPV2SPRITEFX FX)
{
   /*if( !g_App.isFocus() && !Custom.gWindowed)//BLBL Freeze test
   {
      return V2SPRITE_OK;
   }*/
   
   long          wClipXl = 65536;     // X left   Clipping Value.
   long          wClipXr = 0;         // X right  Clipping Value.
   long          wClipYt = 0;         // Y top    Clipping Value.
   long          wClipYb = 65536;     // Y bottom Clipping Value.
   LPDIRECTDRAWSURFACE lpDirectDrawSurface = lpDXDirectDraw->GetBackBufferDirect();
   BOOL boOutline   = FALSE;
   BOOL boInvisible = FALSE;
   
   RECT sourceRect, destRect;

   // Applying Corection
   if (FX) 
   {
      if (!(FX->dwFX & FX_NOCORRECTION)) 
      {
         xPos += m_lpV2SpriteInfo->Header.shOffX2;
         yPos += m_lpV2SpriteInfo->Header.shOffY2;
      }
   } 
   else 
   {
      xPos += m_lpV2SpriteInfo->Header.shOffX2;
      yPos += m_lpV2SpriteInfo->Header.shOffY2;
   }

   sourceRect.left = 0;
   sourceRect.right = m_lpV2SpriteInfo->Header.dwWidth;
   sourceRect.top = 0;
   sourceRect.bottom = m_lpV2SpriteInfo->Header.dwHeight;

   destRect.left = xPos;
   destRect.right = xPos + sourceRect.right;
   destRect.top = yPos;
   destRect.bottom = yPos + sourceRect.bottom;

   // Do FX
   if (FX) 
   {
      if (FX->lpClipRect) 
      {
   		long lLeftBorder   = FX->lpClipRect->left;
		   long lRightBorder  = FX->lpClipRect->right;
		   long lTopBorder    = FX->lpClipRect->top;
		   long lBottomBorder = FX->lpClipRect->bottom;

         WORD wWidth  = m_lpV2SpriteInfo->Header.dwWidth;
         WORD wHeight = m_lpV2SpriteInfo->Header.dwHeight;

         // Out of the Clipping Border.
         xPos += wWidth;
		   if (xPos - wWidth > lRightBorder)         return V2SPRITE_OK;
		   if (yPos > lBottomBorder)        return V2SPRITE_OK;
		   if (xPos <= lLeftBorder) return V2SPRITE_OK;
         if (yPos + wHeight < lTopBorder) return V2SPRITE_OK;

         // Clipping ?
         if (xPos > lRightBorder) {
         // Do we clip on the right ?
            wClipXr = xPos - lRightBorder;
            xPos = lRightBorder;
   			sourceRect.right  = (m_lpV2SpriteInfo->Header.dwWidth) - (destRect.right - lRightBorder);
	   		destRect  .right  = lRightBorder;
         } 
         
         if (xPos - wWidth < lLeftBorder) {
         // Do we clip on the left ?
   			wClipXl = xPos - lLeftBorder+wClipXr;
	   		sourceRect.left  = (lLeftBorder - destRect.left);
   			destRect  .left  = lLeftBorder;
		   }

         if (yPos < lTopBorder) {
         // Do we clip on the top ?
			   wClipYt = lTopBorder;
	   		sourceRect.top  = (lTopBorder - destRect.top);
   			destRect  .top  = lTopBorder;
		   }

         if (yPos + wHeight > lBottomBorder) 
         {
         // Do we clip on the bottom ?
            wClipYb = lBottomBorder;
   			sourceRect.bottom = (m_lpV2SpriteInfo->Header.dwHeight) - (destRect.bottom - lBottomBorder);
	   		destRect  .bottom = lBottomBorder;
         }
      } 
      else 
      {
         xPos = xPos + m_lpV2SpriteInfo->Header.dwWidth;
      }

      if (FX->lpDirectDrawSurface) 
      {
         lpDirectDrawSurface = FX->lpDirectDrawSurface;
      } 
      else 
      {
         lpDirectDrawSurface = lpDXDirectDraw->GetBackBufferDirect();
      }

      if (FX->dwFX & FX_OUTLINE)
         boOutline = TRUE;

      if (FX->lpWrapRect) {
	   // Wrap Sprite around the Screen ?
         long LeftBorder   = FX->lpWrapRect->left;
	   	long RightBorder  = FX->lpWrapRect->right;
   		long TopBorder    = FX->lpWrapRect->top;
		   long BottomBorder = FX->lpWrapRect->bottom;

         WORD wWidth  = m_lpV2SpriteInfo->Header.dwWidth;
         WORD wHeight = m_lpV2SpriteInfo->Header.dwHeight;

         RECT Dest[4];
		   RECT Source[4];

      memset(Dest,   0, sizeof(RECT)*4);
		memset(Source, 0, sizeof(RECT)*4);

   	BOOL Adjust;
      // Out of Bound ?
      do {
         Adjust = FALSE;
         if (destRect.left >= RightBorder) {
   			destRect.left  -= RightBorder;
			   destRect.right -= RightBorder;
            Adjust = TRUE;
		   }
		   if (destRect.left < LeftBorder) {
   			destRect.left  += RightBorder;
			   destRect.right += RightBorder;
            Adjust = TRUE;
		   }

   		if (destRect.top >= BottomBorder) {
			   destRect.top    -= BottomBorder;
   			destRect.bottom -= BottomBorder;
            Adjust = TRUE;
		   }
   		if (destRect.top < TopBorder) {
			   destRect.top    += BottomBorder;
   			destRect.bottom += BottomBorder;
            Adjust = TRUE;
		   }
      } while (Adjust);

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

         V2SPRITEFX spritefx;
         ZeroMemory(&spritefx, sizeof(V2SPRITEFX));
         spritefx.lpDirectDrawSurface = FX->lpDirectDrawSurface;
         spritefx.dwFX = FX_NOCORRECTION;

         spritefx.lpClipRect = &Dest[0];
         DrawNCKMirrorSprite(Dest[0].left - Source[0].left, Dest[0].top - Source[0].top, &spritefx);
         spritefx.lpClipRect = &Dest[1];
         DrawNCKMirrorSprite(Dest[1].left - Source[1].left, Dest[1].top - Source[1].top, &spritefx);
         spritefx.lpClipRect = &Dest[2];
         DrawNCKMirrorSprite(Dest[2].left - Source[2].left, Dest[2].top - Source[2].top, &spritefx);
         spritefx.lpClipRect = &Dest[3];
         DrawNCKMirrorSprite(Dest[3].left - Source[3].left, Dest[3].top - Source[3].top, &spritefx);
		
         return V2SPRITE_OK;
      }

      if (FX->dwFX & FX_NODRAW) {
         boInvisible = TRUE;
      }
   }
	
   t5c::bench_reference::Placement(m_strName,destRect,sourceRect,FX?FX->dwFX:0);
   const NckDrawParams params = {
      static_cast<int32_t>(xPos), static_cast<int32_t>(yPos),
      static_cast<int32_t>(wClipXr), static_cast<int32_t>(wClipXl),
      static_cast<int32_t>(wClipYt), static_cast<int32_t>(wClipYb),
      m_lpV2SpriteInfo->Header.dwHeight,
      NckMirror | (boOutline ? NckOutline : 0u) | (boInvisible ? NckInvisible : 0u) |
         (OVERLAP ? NckOverlap : 0u),
      boOutline ? static_cast<uint32_t>(FX->dwOutlineColor) : 0u,
      {lpDXDirectDraw->bRDown, lpDXDirectDraw->bGDown, lpDXDirectDraw->bBDown},
      {lpDXDirectDraw->bRUp, lpDXDirectDraw->bGUp, lpDXDirectDraw->bBUp}
   };
   return t5c::world_capture::FrameScope::NckDraw(lpDirectDrawSurface,
      m_lpV2SpriteInfo->Data.lpbChunck, m_lpV2SpriteInfo->Header.dwDataUnpack,
      m_pRefDataPal, params,m_strName,m_lpV2SpriteInfo->Header.dwWidth);
}


HRESULT CV2Sprite::DrawNMSemiTrans(LONG xPos, LONG yPos, LPV2SPRITEFX FX)
{
   RECT sourceRect;
   sourceRect.left = 0;
   sourceRect.right = m_lpV2SpriteInfo->Header.dwWidth;
   sourceRect.top = 0;
   sourceRect.bottom = m_lpV2SpriteInfo->Header.dwHeight;


   LPDIRECTDRAWSURFACE ToBlit = FX->lpDirectDrawSurface;
   if (!ToBlit)
      ToBlit = lpDXDirectDraw->GetBackBufferDirect();

   // Normal 
   BYTE   bRDown = lpDXDirectDraw->bRDown;
   BYTE   bGDown = lpDXDirectDraw->bGDown;
   BYTE   bBDown = lpDXDirectDraw->bBDown;
   BYTE   bRUp = lpDXDirectDraw->bRUp;
   BYTE   bGUp = lpDXDirectDraw->bGUp;
   BYTE   bBUp = lpDXDirectDraw->bBUp;

   WORD wPal = m_lpV2SpriteInfo->Header.ushTransColor*3;
   WORD wRed   = (m_pRefDataPal[wPal  ])>>bRDown;
   WORD wGreen = (m_pRefDataPal[wPal+1])>>bGDown;
   WORD wBlue  = (m_pRefDataPal[wPal+2])>>bBDown;
   
   DWORD dwColor = (wRed<<bRUp)+(wGreen<<bGUp)+(wBlue<<bBUp);

   if (FX) 
   {
      if (!(FX->dwFX & FX_NOCORRECTION)) 
      {
         xPos += m_lpV2SpriteInfo->Header.shOffX1;
         yPos += m_lpV2SpriteInfo->Header.shOffY1;
      }
   } 
   else 
   {
      xPos += m_lpV2SpriteInfo->Header.shOffX1;
      yPos += m_lpV2SpriteInfo->Header.shOffY1;
   }

   
   return V2SPRITE_OK;
}



//////////////////////////////////////////////////////////////////////////////////
// TransAlphaImproved - 
//////////////////////////////////////////////////////////////////////////////////
HRESULT CV2Sprite::TransAlphaImproved(LPDIRECTDRAWSURFACE src, LPDIRECTDRAWSURFACE dest,LONG lDestX, LONG lDestY,LONG lDestW,LONG lDestH, RECT srcRect, WORD ALPHA, DWORD ColorKey, WORD BPP)
{
   return t5c::render::BlendLockedSpriteRgb565(src, dest, lDestX, lDestY, srcRect,
       ALPHA, ColorKey, BPP);
}

HRESULT CV2Sprite::TransAlphaGlow(LPDIRECTDRAWSURFACE src, LPDIRECTDRAWSURFACE dest,LONG lDestX, LONG lDestY,LONG lDestW,LONG lDestH, RECT srcRect, DWORD ColorKey, WORD BPP,int dwDiv,DWORD ColorKey2)
{
   const DDPIXELFORMAT& format = lpDXDirectDraw->ddsd.ddpfPixelFormat;
   const SpriteGlowChannels channels = {
       {static_cast<unsigned int>(format.dwRBitMask), static_cast<unsigned int>(format.dwGBitMask),
        static_cast<unsigned int>(format.dwBBitMask)},
       {lpDXDirectDraw->bRDown, lpDXDirectDraw->bGDown, lpDXDirectDraw->bBDown},
       {lpDXDirectDraw->bRUp, lpDXDirectDraw->bGUp, lpDXDirectDraw->bBUp}
   };
   return t5c::render::GlowLockedSpriteRgb16(src, dest, lDestX, lDestY, srcRect,
       ColorKey, BPP, dwDiv, ColorKey2, channels);
}


//////////////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////////////
AnimV2Sprite::AnimV2Sprite( void ) 
{
   curFrame = 0;
   running  = true;
}

// Destructor ////////////////////////////////////////////////////////////////////////////
AnimV2Sprite::~AnimV2Sprite( void )
{
   // Delete each frame.
   for(UINT i = 0; i < frames.size(); i++ )
   {
      delete frames[ i ];
   }
}

//////////////////////////////////////////////////////////////////////////////////////////
//  Animates the sprite.
//  Draw the Sprite to Screen. 
// 
//////////////////////////////////////////////////////////////////////////////////////////
// Return: HRESULT, 
//////////////////////////////////////////////////////////////////////////////////////////
HRESULT AnimV2Sprite::DrawSpriteN(LONG xPos,LONG yPos,LPV2SPRITEFX FX)
{
    if( curFrame > frames.size() )
        curFrame = 0;

    // Frame 0 is this sprite
    if( curFrame == 0 )
    {
        curFrame++;
        return CV2Sprite::DrawSpriteN( xPos, yPos, FX );
    }

    HRESULT r = frames[ curFrame - 1 ]->DrawSpriteN( xPos, yPos, FX );
    
    if( running )
        curFrame++;

    return r;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Animates the sprite.
// 
//////////////////////////////////////////////////////////////////////////////////////////
void AnimV2Sprite::DrawSprite(int xPos,int yPos,RECT *Clip,RECT *OutBound,RECT *Wrap,LPDIRECTDRAWSURFACE ToBlit,
                              char FX,signed char Format,BOOL ParamDither)
{
    if( curFrame > frames.size() )
        curFrame = 0;

    // Frame 0 is this sprite.
    if( curFrame == 0 )
    {
        curFrame++;
        CV2Sprite::DrawSprite( xPos, yPos, Clip, OutBound, Wrap, ToBlit, FX, Format, ParamDither );
    }

    frames[ curFrame - 1 ]->DrawSprite( xPos, yPos, Clip, OutBound, Wrap, ToBlit, FX, Format, ParamDither );
    
    if( running )
        curFrame++;
}
    
//////////////////////////////////////////////////////////////////////////////////////////
//  Adds a frame to the animation.
// 
//////////////////////////////////////////////////////////////////////////////////////////
void AnimV2Sprite::AddFrame(const char *frameId)
{
    // Create the frame
    CV2Sprite *sprite = new CV2Sprite;
    sprite->CreateSprite( frameId ); 

    // Add it to the frames.
    frames.push_back( sprite );

}

//////////////////////////////////////////////////////////////////////////////////////////
// Runs the animation
// 
//////////////////////////////////////////////////////////////////////////////////////////
void AnimV2Sprite::Play( void )
{
    running = true;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Stops the animation and reset the current frame.
// 
//////////////////////////////////////////////////////////////////////////////////////////
void AnimV2Sprite::Stop( void )
{
    running = false;
    curFrame = 0;
}

//////////////////////////////////////////////////////////////////////////////////////////
// Stops the animation at the current frame.
// 
//////////////////////////////////////////////////////////////////////////////////////////
void AnimV2Sprite::Pause( void )
{
    running = false;
}
