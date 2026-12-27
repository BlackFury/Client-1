#include "PowerDebug.h"

#ifndef __Vircom_Bitmap_084503071597
#define __Vircom_Bitmap_084503071597

class Bitmap {
   public:
      unsigned long *BitmapData;
		unsigned long Temp;
      int capacity;
      int  xMap;
		int  yMap;

      Bitmap(void) {
         BitmapData = NULL;
         capacity = xMap = yMap = 0;
      }

      ~Bitmap(void) {
         if (BitmapData)
            delete [] BitmapData;
      }
      
      void SetBitmap(int x, int y, int reserve = 0) {
         const int count=x*y;
         const int size=count>reserve?count:reserve;
         auto* data = new unsigned long[size];
         delete [] BitmapData;
         BitmapData=data;
         capacity=size;
         xMap=x; yMap=y;
         memset(BitmapData,0,count*sizeof(unsigned long));
      }
      bool CanResize(int x,int y) const {
         return BitmapData && x>0 && y>0 && x*y<=capacity;
      }
      void ResizeReserved(int x,int y) {
         if (!CanResize(x,y)) return;
         xMap=x; yMap=y;
         Fill(0);
      }

		void Fill(int t) {
			memset(BitmapData, t, xMap*yMap*sizeof(long));
		}

      unsigned long &operator() (int x, int y);
};

#endif