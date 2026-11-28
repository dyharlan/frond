// Psion Revo family art: keys against the Windermere keyboard matrix, icon bar geometry, hit
// testing, pen mapping, held keys, the charge light and the layouts. With an output folder it
// also writes preview PNGs.
#include "DeviceControls.h"
#include <SDL_image.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <utility>

namespace {
struct Image {
    SDL_Surface* surface;
    SDL_Renderer* renderer;
    Image(int w, int h) {
        surface=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        renderer=SDL_CreateSoftwareRenderer(surface);
        assert(surface && renderer);
        fill({0,0,w,h},26,26,28);
    }
    ~Image() {SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);}
    void fill(SDL_Rect r, Uint8 red, Uint8 green, Uint8 blue) {
        SDL_SetRenderDrawColor(renderer,red,green,blue,255);
        SDL_RenderFillRect(renderer,&r);
    }
    const Uint8* pixel(int x, int y) const {
        return static_cast<const Uint8*>(surface->pixels)+y*surface->pitch+x*4;
    }
    void save(const std::string& path) {
        SDL_RenderPresent(renderer);
        if(IMG_SavePNG(surface,path.c_str())!=0) {std::fprintf(stderr,"%s: %s\n",path.c_str(),IMG_GetError());std::exit(1);}
    }
};

// Blank LCD for the previews: grey-green with a grid, so it isn't taken for a running guest.
void blankLcd(Image& image, const SDL_Rect& r) {
    image.fill(r,178,186,170);
    for(int i=1;i<12;++i)image.fill({r.x+r.w*i/12,r.y,1,r.h},160,168,152);
    for(int i=1;i<4;++i)image.fill({r.x,r.y+r.h*i/4,r.w,1},160,168,152);
}

void draw(Image& image, const RevoLayout& l, RevoVariant variant, const RevoKeysHeld& held, bool charge) {
    drawRevoControls(image.renderer,l,variant,held,charge);
    blankLcd(image,l.screen);
}

bool inside(const SDL_Rect& r, int w, int h) {return r.x>=0 && r.y>=0 && r.x+r.w<=w && r.y+r.h<=h;}

// Counts pixels that differ between two images inside a set of rectangles and outside a margin.
std::pair<int,int> diff(const Image& a, const Image& b, const SDL_Rect& r, const SDL_Rect& r2, int margin) {
    int changed=0,stray=0;
    SDL_Rect all=r;
    if(r2.w>0)SDL_UnionRect(&all,&r2,&all);
    const SDL_Rect near{all.x-margin,all.y-margin,all.w+2*margin,all.h+2*margin};
    for(int y=0;y<a.surface->h;++y)for(int x=0;x<a.surface->w;++x) {
        if(std::memcmp(a.pixel(x,y),b.pixel(x,y),3)==0)continue;
        const SDL_Point p{x,y};
        if(SDL_PointInRect(&p,&r) || (r2.w>0 && SDL_PointInRect(&p,&r2)))++changed;
        else if(!SDL_PointInRect(&p,&near))++stray;
    }
    return {changed,stray};
}
}  // namespace

int main(int argc, char** argv) {
    const std::string out=argc>1 ? argv[1] : "";
    const auto& uk=revoArt(RevoLegends::uk);
    const auto& us=revoArt(RevoLegends::us);

    // Both legend sets list the same keys in the same places; US differs on seven caps, as EPOC's US key
    // map types them.
    assert(uk.count==us.count && uk.count<=128);
    int differ=0;
    for(size_t i=0;i<uk.count;++i) {
        const auto& a=uk.keys[i];const auto& b=us.keys[i];
        assert(std::strcmp(a.name,b.name)==0 && a.part==b.part && a.row==b.row && a.column==b.column);
        assert(SDL_RectEquals(&a.bounds,&b.bounds) && a.lower.w==b.lower.w);
        if(std::strcmp(a.legend,b.legend) || std::strcmp(a.upper,b.upper) || std::strcmp(a.fn,b.fn))++differ;
    }
    assert(differ==7);
    for(size_t i=0;i<us.count;++i) {
        const std::string name=us.keys[i].name;
        if(name=="comma") assert(std::strcmp(us.keys[i].upper,"?")==0);
        if(name=="dot") assert(std::strcmp(us.keys[i].upper,"'")==0);
        if(name=="l") assert(std::strcmp(us.keys[i].fn,"|")==0);
    }
    assert(revoDefaultLegends(RevoVariant::revo)==RevoLegends::uk && revoDefaultLegends(RevoVariant::revoPlus)==RevoLegends::uk);
    assert(revoDefaultLegends(RevoVariant::mako)==RevoLegends::us && revoDefaultLegends(RevoVariant::psion618c)==RevoLegends::us);

    // 53 keys, one per matrix place: 8 columns of 7 rows less the 5mx's three dictaphone keys.
    // The 14 icons are off the matrix. Names unique.
    std::set<std::string> names;
    std::set<std::pair<int,int>> matrix;
    int icons=0;
    for(size_t i=0;i<uk.count;++i) {
        const auto& k=uk.keys[i];
        assert(names.insert(k.name).second);
        assert(revoKeyIndex(RevoLegends::uk,k.name)==int(i) && revoKeyIndex(RevoLegends::us,k.name)==int(i));
        if(k.part==RevoPart::silkscreen) {++icons;assert(k.row<0 && k.column<0 && *k.legend);continue;}
        assert(k.row>=0 && k.row<7 && k.column>=0 && k.column<8);
        assert(matrix.insert({k.row,k.column}).second);
    }
    assert(icons==14 && matrix.size()==53);
    for(auto unused : {std::pair{6,0},std::pair{6,1},std::pair{5,7}})assert(!matrix.count(unused));
    // Legends outside ASCII are only the four symbols the art draws itself.
    const std::set<std::string> symbols{"\xc2\xa3","\xe2\x82\xac","\xc3\x97","\xc3\xb7"};
    for(const auto* art : {&uk,&us})
        for(size_t i=0;i<art->count;++i)
            for(const char* text : {art->keys[i].legend,art->keys[i].upper,art->keys[i].fn})
                for(const char* p=text;*p;) {
                    const auto c=static_cast<unsigned char>(*p);
                    if(c<0x80) {++p;continue;}
                    const size_t len=c>=0xe0 ? 3 : 2;
                    assert(symbols.count(std::string(p,len)));
                    p+=len;
                }

    // Keys inside the keyboard without overlapping; icons inside the digitiser, off the LCD,
    // tiling the strip left of it and the row under it.
    const SDL_Rect lcd{revoLcdX,revoLcdY,480,160};
    int iconArea=0;
    for(size_t i=0;i<uk.count;++i) {
        const auto& a=uk.keys[i];
        const bool keys=a.part==RevoPart::keyboard;
        const int w=keys ? revoBodyWidth : revoDigitiserWidth,h=keys ? revoKeyboardHeight : revoDigitiserHeight;
        assert(inside(a.bounds,w,h) && a.bounds.w>=24 && a.bounds.h>=(keys ? 24 : 20));
        if(a.lower.w>0)assert(keys && inside(a.lower,w,h) && a.lower.y==a.bounds.y+a.bounds.h);
        if(keys)assert(!SDL_HasIntersection(&a.bounds,&revoChargeLight));
        else {assert(!SDL_HasIntersection(&a.bounds,&lcd));iconArea+=a.bounds.w*a.bounds.h;}
        for(size_t j=i+1;j<uk.count;++j) {
            const auto& b=uk.keys[j];
            if(b.part!=a.part)continue;
            for(const auto* r : {&a.bounds,&a.lower})for(const auto* s : {&b.bounds,&b.lower})
                if(r->w>0 && s->w>0)assert(!SDL_HasIntersection(r,s));
        }
    }
    assert(iconArea==41*165+revoDigitiserWidth*38);

    // Layouts: centred, inside the view, filling one side, the LCD 3:1 in the panel, every key
    // and icon hit at its centre, the LCD hitting nothing, pen points in digitiser units.
    for(auto view : {SDL_Point{1080,2400},SDL_Point{2400,1080},SDL_Point{1920,1080},SDL_Point{800,600},SDL_Point{551,434}}) {
        for(bool keyboard : {true,false}) {
            const auto l=revoLayout(view.x,view.y,keyboard);
            assert(inside(l.body,view.x,view.y));
            assert(std::abs(2*l.body.x+l.body.w-view.x)<=1 && std::abs(2*l.body.y+l.body.h-view.y)<=1);
            assert(l.body.w>=view.x-1 || l.body.h>=view.y-1);
            assert(std::abs(l.screen.w-3*l.screen.h)<=3);
            SDL_Rect u;
            SDL_UnionRect(&l.panel,&l.screen,&u);assert(SDL_RectEquals(&u,&l.panel));
            SDL_UnionRect(&l.lid,&l.panel,&u);assert(SDL_RectEquals(&u,&l.lid));
            assert(keyboard==(l.keyboard.w>0));
            if(keyboard)assert(l.keyboard.y==l.lid.y+l.lid.h && l.keyboard.y+l.keyboard.h==l.body.y+l.body.h);
            else assert(SDL_RectEquals(&l.lid,&l.body));
            for(size_t i=0;i<uk.count;++i) {
                const auto r=revoKeyRect(l,uk.keys[i]);
                const bool shown=uk.keys[i].part==RevoPart::silkscreen || keyboard;
                assert(shown==(r.w>0));
                if(!shown)continue;
                assert(revoKeyAt(l,r.x+r.w/2,r.y+r.h/2)==int(i));
                const auto lower=revoKeyLowerRect(l,uk.keys[i]);
                if(lower.w>0)assert(revoKeyAt(l,lower.x+lower.w/2,lower.y+lower.h/2)==int(i));
            }
            const int cx=l.screen.x+l.screen.w/2,cy=l.screen.y+l.screen.h/2;
            assert(revoKeyAt(l,cx,cy)<0);
            int px,py;
            assert(revoPenPoint(l,cx,cy,px,py));
            assert(std::abs(px-(revoLcdX+240))<=1 && std::abs(py-(revoLcdY+80))<=1);
            assert(revoPenPoint(l,l.panel.x,l.panel.y,px,py) && px==0 && py==0);
            assert(revoPenPoint(l,l.panel.x+l.panel.w-1,l.panel.y+l.panel.h-1,px,py));
            assert(px==revoDigitiserWidth-1 && py==revoDigitiserHeight-1);
            assert(!revoPenPoint(l,l.panel.x-1,cy,px,py) && !revoPenPoint(l,cx,l.panel.y+l.panel.h,px,py));
            // An icon's centre reaches the guest inside that icon's digitiser rectangle.
            const auto& find=uk.keys[revoKeyIndex(RevoLegends::uk,"icon-zoom-in")];
            const auto fr=revoKeyRect(l,find);
            assert(revoPenPoint(l,fr.x+fr.w/2,fr.y+fr.h/2,px,py));
            const SDL_Point pen{px,py};
            assert(SDL_PointInRect(&pen,&find.bounds));
        }
    }

    // Holding a key or icon changes the picture near it only; the charge light the same.
    const auto l=revoLayout(1400,1104,true);
    Image released(1400,1104);
    draw(released,l,RevoVariant::revo,RevoKeysHeld{},false);
    for(size_t i=0;i<uk.count;++i) {
        RevoKeysHeld one;assert(one.Set(uk.keys[i].name,true) && one.Count()==1);
        Image pressed(1400,1104);
        draw(pressed,l,RevoVariant::revo,one,false);
        const auto r=revoKeyRect(l,uk.keys[i]);
        // Icon names are printed in the strip under the panel.
        const int margin=uk.keys[i].part==RevoPart::silkscreen ? r.h/2+40 : 12;
        const auto [changed,stray]=diff(released,pressed,r,revoKeyLowerRect(l,uk.keys[i]),margin);
        if(stray || changed<8) {
            std::fprintf(stderr,"%s: %d changed, %d stray\n",uk.keys[i].name,changed,stray);
            return 1;
        }
    }
    {
        Image lit(1400,1104);
        draw(lit,l,RevoVariant::revo,RevoKeysHeld{},true);
        const auto light=revoScaledRect(l,RevoPart::keyboard,revoChargeLight);
        const auto [changed,stray]=diff(released,lit,light,{0,0,0,0},int(l.keyboard.w*10/revoBodyWidth)+2);
        if(stray || changed<8) {std::fprintf(stderr,"charge light: %d changed, %d stray\n",changed,stray);return 1;}
    }
    // The variants differ only in the body, the badge and the legends.
    for(auto v : {RevoVariant::revoPlus,RevoVariant::mako,RevoVariant::psion618c}) {
        Image other(1400,1104);
        draw(other,l,v,RevoKeysHeld{},false);
        int changed=0;
        for(int y=0;y<1104;++y)for(int x=0;x<1400;++x)changed+=std::memcmp(released.pixel(x,y),other.pixel(x,y),3)!=0;
        assert(changed>0);
    }
    std::printf("revo art: %zu keys and icons, matrix, geometry, layouts, pen points, held keys and charge light pass\n",uk.count);
    if(out.empty())return 0;

    // Previews: each variant whole, the Revo charging, keys and icons held, and the keyboard
    // alone at 3x its units.
    RevoKeysHeld chord;
    for(const char* name : {"lshift","q","enter","fn","up","icon-agenda","icon-zoom-in"})chord.Set(name,true);
    struct Preview { const char* name; RevoVariant variant; bool charge; bool held; };
    for(const auto& p : {Preview{"revo",RevoVariant::revo,false,false},Preview{"revo-plus",RevoVariant::revoPlus,false,false},
                         Preview{"mako",RevoVariant::mako,false,false},Preview{"psion-618c",RevoVariant::psion618c,false,false},
                         Preview{"revo-charging",RevoVariant::revo,true,false},Preview{"revo-held",RevoVariant::revo,false,true}}) {
        const int w=1653,h=w*(revoLidHeight+revoKeyboardHeight)/revoBodyWidth;
        Image image(w,h);
        draw(image,revoLayout(w,h,true),p.variant,p.held ? chord : RevoKeysHeld{},p.charge);
        image.save(out+"/"+p.name+".png");
    }
    {
        const int w=3*revoBodyWidth,h=3*revoKeyboardHeight;
        Image image(w,h);
        RevoLayout k{{0,0,w,h},{0,0,0,0},{0,0,0,0},{0,0,0,0},{0,0,w,h}};
        drawRevoControls(image.renderer,k,RevoVariant::revo,RevoKeysHeld{},false);
        image.save(out+"/keyboard-3x-uk.png");
        Image us3(w,h);
        drawRevoControls(us3.renderer,k,RevoVariant::mako,RevoKeysHeld{},true);
        us3.save(out+"/keyboard-3x-us-charging.png");
    }
    {
        const int w=1920,h=1080;
        Image image(w,h);
        draw(image,revoLayout(w,h,false),RevoVariant::revo,RevoKeysHeld{},false);
        image.save(out+"/revo-lid-only.png");
    }
    std::printf("previews written to %s\n",out.c_str());
    return 0;
}
