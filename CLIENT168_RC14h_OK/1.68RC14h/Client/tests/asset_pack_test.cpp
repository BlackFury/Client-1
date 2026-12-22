#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include "IDirectXPcx.H"
#include "RustAssetPacks.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)
static const unsigned char green[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,2,8,2,0,0,0,253,212,154,115,0,0,0,15,73,68,65,84,120,156,99,96,248,207,0,66,16,10,0,27,242,3,253,109,84,184,199,0,0,0,0,73,69,78,68,174,66,96,130};
static const unsigned char red[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,2,8,2,0,0,0,253,212,154,115,0,0,0,16,73,68,65,84,120,156,99,248,207,192,0,68,12,16,10,0,31,238,3,253,139,95,20,212,0,0,0,0,73,69,78,68,174,66,96,130};
static const unsigned char blue[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,2,8,2,0,0,0,253,212,154,115,0,0,0,15,73,68,65,84,120,156,99,96,96,248,15,70,96,10,0,23,246,3,253,126,235,55,243,0,0,0,0,73,69,78,68,174,66,96,130};
static bool Put(const char* path, const void* data, size_t size) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data,1,size,f)==size;
    return fclose(f)==0 && ok;
}
static bool Dir(const char* path) {
    return CreateDirectoryA(path,NULL) || GetLastError()==ERROR_ALREADY_EXISTS;
}
struct Image : t5c::render::ImageTarget {
    unsigned short expect=0;
    int uploads=0;
    bool DescribeFormat(t5c::render::PixelFormat& f) const override { f=t5c::render::Rgb565Format(); return true; }
    bool Upload(const t5c::render::ImageView& i) override {
        if(i.width!=2 || i.height!=2 || i.pitch!=4 || i.byteCount!=8) return false;
        for(size_t p=0;p<8;p+=2) {
            unsigned short got=0;
            memcpy(&got,i.pixels+p,2);
            if(got!=expect) return false;
        }
        ++uploads;
        return true;
    }
};
int wmain(int argc,wchar_t**argv) {
    CHECK(argc==2 && SetCurrentDirectoryW(argv[1]));
    for(const char* dir:{"mods","mods/high","mods/high/screens","mods/low","mods/low/screens","assets","assets/screens"})
        CHECK(Dir(dir));
    const char* manifest="high\r\nlow\r\n../escape\r\n";
    CHECK(Put("mods/enabled.txt",manifest,strlen(manifest)));
    CHECK(Put("mods/high/screens/startup.png","broken",6));
    CHECK(Put("mods/low/screens/startup.png",green,sizeof(green)));
    CHECK(Put("assets/screens/startup.png",red,sizeof(red)));
    CHECK(Put("assets/screens/world.png",blue,sizeof(blue)));
    IDirectXPcx loader;
    Image image; std::string chosen;
    image.expect=0x07e0;
    CHECK(loader.LoadPackScreen("startup",2,2,image,chosen));
    CHECK(chosen=="mods/low/screens/startup.png" && image.uploads==1);
    CHECK(Put("mods/high/screens/startup.png",red,sizeof(red)));
    image.expect=0xf800;
    CHECK(loader.LoadPackScreen("startup",2,2,image,chosen));
    CHECK(chosen=="mods/high/screens/startup.png" && image.uploads==2);
    image.expect=0x001f;
    CHECK(loader.LoadPackScreen("world",2,2,image,chosen));
    CHECK(chosen=="assets/screens/world.png" && image.uploads==3);
    CHECK(DeleteFileA("assets/screens/world.png"));
    CHECK(!loader.LoadPackScreen("world",2,2,image,chosen) && chosen.empty() && image.uploads==3);
    CHECK(!loader.LoadPackScreen("../escape",2,2,image,chosen));
    puts("Native asset pack -> PNG -> RGB565 target: priority, corrupt fallback, base provider, missing, pixels OK");
    return 0;
}
