#include "DeviceControls.h"
#include "ZaurusGlyphs.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <tuple>
#include <vector>

namespace {
struct Rgb { float r, g, b; };
Rgb mix(Rgb a, Rgb b, float t) {return {a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t};}
Rgb operator*(Rgb a, float k) {return {a.r*k,a.g*k,a.b*k};}
Rgb operator+(Rgb a, Rgb b) {return {a.r+b.r,a.g+b.g,a.b+b.b};}
float clamp01(float v) {return std::min(1.f,std::max(0.f,v));}
float segment(float x, float y, float ax, float ay, float bx, float by) {
    const float px=x-ax,py=y-ay,qx=bx-ax,qy=by-ay;
    const float t=clamp01((px*qx+py*qy)/(qx*qx+qy*qy));
    return std::hypot(px-qx*t,py-qy*t);
}
float ring(float x, float y, float cx, float cy, float radius) {
    return std::fabs(std::hypot(x-cx,y-cy)-radius);
}
float ellipse(float x, float y, float rx, float ry) {
    const float k0=std::hypot(x/rx,y/ry),k1=std::hypot(x/(rx*rx),y/(ry*ry));
    return k1>0 ? std::fabs(k0*(k0-1)/k1) : rx;
}
// Signed distance to a rectangle given by its corners; negative inside.
float box(float x, float y, float x0, float y0, float x1, float y1) {
    const float qx=std::fabs(x-(x0+x1)*0.5f)-(x1-x0)*0.5f,qy=std::fabs(y-(y0+y1)*0.5f)-(y1-y0)*0.5f;
    return std::hypot(std::max(qx,0.f),std::max(qy,0.f))+std::min(std::max(qx,qy),0.f);
}
// Signed distance to a simple polygon, any winding or shape; negative inside.
template <size_t N>
float polygon(float x, float y, const std::array<std::array<float,2>,N>& p) {
    float d=1e9f,sign=1;
    for(size_t i=0,j=N-1;i<N;j=i++) {
        const auto& a=p[i];const auto& b=p[j];
        d=std::min(d,segment(x,y,a[0],a[1],b[0],b[1]));
        const bool c0=y>=a[1],c1=y<b[1],c2=(b[0]-a[0])*(y-a[1])>(b[1]-a[1])*(x-a[0]);
        if((c0 && c1 && c2) || (!c0 && !c1 && !c2))sign=-sign;
    }
    return sign*d;
}
// Distance to a circular arc running clockwise on screen from angle a0 to a1, in radians.
float arc(float x, float y, float cx, float cy, float r, float a0, float a1) {
    const float tau=6.2831853f;
    float a=std::atan2(y-cy,x-cx);
    while(a<a0)a+=tau;
    while(a>=a0+tau)a-=tau;
    if(a<=a1)return std::fabs(std::hypot(x-cx,y-cy)-r);
    return std::min(std::hypot(x-cx-r*std::cos(a0),y-cy-r*std::sin(a0)),
                    std::hypot(x-cx-r*std::cos(a1),y-cy-r*std::sin(a1)));
}
float degrees(float d) {return d*0.017453293f;}

// Distance to the thin line icons on the app keys, in strip units from the key centre.
float iconDistance(DeviceControlIcon icon, float x, float y) {
    float d=1e9f;
    auto line=[&](float ax,float ay,float bx,float by) {d=std::min(d,segment(x,y,ax,ay,bx,by));};
    switch(icon) {
        case DeviceControlIcon::home:
            line(-7,-0.5f,0,-7);line(0,-7,7,-0.5f);line(-5,-2.2f,-5,6);line(5,-2.2f,5,6);
            line(-5,6,5,6);line(-1.6f,6,-1.6f,1.8f);line(-1.6f,1.8f,1.6f,1.8f);line(1.6f,1.8f,1.6f,6);
            break;
        case DeviceControlIcon::calendar: {
            // A small grid with a clock face over its lower-left corner.
            const float cx=-3.6f,cy=2.6f,r=4.2f;
            if(std::hypot(x-cx,y-cy)>r+1.4f) {
                line(-2,-6,7.5f,-6);line(7.5f,-6,7.5f,4.5f);line(-2,4.5f,7.5f,4.5f);line(-2,-6,-2,4.5f);
                line(1.2f,-6,1.2f,4.5f);line(4.4f,-6,4.4f,4.5f);line(-2,-2.5f,7.5f,-2.5f);line(-2,1,7.5f,1);
            }
            d=std::min(d,ring(x,y,cx,cy,r));line(cx,cy,cx,cy-2.4f);line(cx,cy,cx+1.8f,cy);
            break;
        }
        case DeviceControlIcon::contacts: {
            const SDL_Rect card{-8,-6,16,12};
            d=std::min(d,std::fabs(deviceRoundedDistance(card,1.5f,x,y)));
            d=std::min(d,ring(x,y,-3.6f,-1.6f,1.9f));
            if(y<=4.4f)d=std::min(d,ring(x,y,-3.6f,4.4f,3.1f));
            line(1,-2.6f,5.6f,-2.6f);line(1,0.6f,5.6f,0.6f);line(1,3.6f,4.4f,3.6f);
            break;
        }
        case DeviceControlIcon::web:
            d=std::min(d,ring(x,y,0,0,7));d=std::min(d,ellipse(x,y,3,7));
            line(-7,0,7,0);line(0,-7,0,7);line(-6,-3.6f,6,-3.6f);line(-6,3.6f,6,3.6f);
            break;
        case DeviceControlIcon::tasks:
            // Two list rows: a ticked row and an open box, each with a line of text.
            line(-7.5f,-3.6f,-5.6f,-1.6f);line(-5.6f,-1.6f,-2.2f,-6.2f);line(0.5f,-3.4f,7.5f,-3.4f);
            d=std::min(d,std::fabs(box(x,y,-7.3f,1.6f,-3,5.9f)));line(0.5f,3.8f,7.5f,3.8f);
            break;
        case DeviceControlIcon::notes:
            // A handwritten loop and a pen stroke.
            d=arc(x,y,-2.6f,0.4f,4.6f,degrees(-30),degrees(250));
            d=std::min(d,arc(x,y,-1.6f,1,2.2f,degrees(140),degrees(330)));
            line(-1.6f+2.2f*std::cos(degrees(330)),1+2.2f*std::sin(degrees(330)),
                 -2.6f+4.6f*std::cos(degrees(-30)),0.4f+4.6f*std::sin(degrees(-30)));
            line(3,5.2f,8,-5.2f);
            break;
        case DeviceControlIcon::media: {
            // A camera seen from the front: body, viewfinder bump, lens and flash.
            const SDL_Rect body{-8,-4,16,11};
            d=std::fabs(deviceRoundedDistance(body,1.6f,x,y));
            if(y<-4) {line(-5.6f,-4,-5,-6.4f);line(-5,-6.4f,-1.6f,-6.4f);line(-1.6f,-6.4f,-1,-4);}
            d=std::min(d,ring(x,y,2.4f,1.6f,2.9f));
            d=std::min(d,std::hypot(x+4.6f,y+0.8f)-0.6f);
            break;
        }
        case DeviceControlIcon::music: {
            // Two beamed eighth notes with filled heads.
            line(-2.2f,3.6f,-2.2f,-5.4f);line(5,2.2f,5,-6.8f);
            line(-2.2f,-5.4f,5,-6.8f);d=std::min(d,segment(x,y,-2.2f,-4.2f,5,-5.6f)-0.3f);
            for(auto [hx,hy]:{std::pair<float,float>{-4.3f,4},{2.9f,2.6f}}) {
                // Heads tilt up to the right.
                const float c=0.9397f,sn=-0.342f,u=(x-hx)*c-(y-hy)*sn,v=(x-hx)*sn+(y-hy)*c;
                const float k=std::hypot(u/2.3f,v/1.6f);
                d=std::min(d,k<=1 ? 0.f : ellipse(u,v,2.3f,1.6f));
            }
            break;
        }
        case DeviceControlIcon::phone: {
            // A telephone handset lying diagonally, the ear and mouth cups facing up and right.
            const float cx=6.4f,cy=-6.4f,r=10.8f;
            d=arc(x,y,cx,cy,r,degrees(98),degrees(172))-0.8f;
            for(float a:{degrees(98),degrees(172)}) {
                const float ex=cx+r*std::cos(a),ey=cy+r*std::sin(a);
                d=std::min(d,segment(x,y,ex,ey,ex-std::cos(a)*2.6f,ey-std::sin(a)*2.6f)-1.7f);
            }
            break;
        }
        case DeviceControlIcon::memo: {
            // A note pad with lines of writing and a pencil across its corner.
            const float px0=7.8f,py0=-7.8f,px1=1.2f,py1=0.6f;
            const float pencil=segment(x,y,px0,py0,px1,py1);
            if(pencil>2.4f) {
                d=std::fabs(box(x,y,-7,-5.6f,3.4f,7.4f));
                line(-7,-5.6f,3.4f,-5.6f);line(-7,-4.4f,3.4f,-4.4f);
                for(float row:{-1.6f,1.4f,4.4f})line(-5,row,1.6f,row);
            }
            d=std::min(d,pencil-0.9f);
            const std::array<std::array<float,2>,3> tip{{{0.2f,-0.6f},{2.4f,1.6f},{-0.8f,2.6f}}};
            d=std::min(d,polygon(x,y,tip));
            break;
        }
        case DeviceControlIcon::graffiti:
            // A pen writing a looped stroke.
            d=arc(x,y,-3.4f,2.2f,3,degrees(60),degrees(330));
            line(-3.4f+3*std::cos(degrees(60)),2.2f+3*std::sin(degrees(60)),3,5.6f);
            line(7.4f,-7.4f,1.6f,-1.6f);
            d=std::min(d,segment(x,y,6.2f,-6.2f,2.6f,-2.6f)-1.1f);
            line(1.6f,-1.6f,0.4f,0.4f);
            break;
        case DeviceControlIcon::back:
            // A U-turn arrow pointing back to the left.
            d=arc(x,y,1,0,4.6f,degrees(-90),degrees(90));
            line(1,-4.6f,-6,-4.6f);line(1,4.6f,-3,4.6f);
            line(-6,-4.6f,-2.8f,-7.8f);line(-6,-4.6f,-2.8f,-1.4f);
            break;
        case DeviceControlIcon::inbox:
            // An envelope with its flap folded down to the middle.
            d=std::fabs(box(x,y,-7.5f,-5,7.5f,5.5f));
            line(-7.5f,-5,0,1);line(0,1,7.5f,-5);
            break;
        case DeviceControlIcon::start:
            // A menu: three lines, each with a dot before it.
            for(float row:{-4.5f,0.f,4.5f}) {
                d=std::min(d,std::hypot(x+6,y-row)-1.1f);
                line(-2.6f,row,6.5f,row);
            }
            break;
        case DeviceControlIcon::ok:
            // "OK" in a ring.
            d=ring(x,y,0,0,8);
            d=std::min(d,ellipse(x+2.9f,y,2.2f,3.4f));
            line(1.6f,-3.4f,1.6f,3.4f);line(1.6f,0.4f,5,-3.4f);line(2.6f,-0.6f,5,3.4f);
            break;
        case DeviceControlIcon::wireless:
            // A dot sending waves both ways.
            d=std::hypot(x,y)-1.6f;
            for(float r:{4.4f,7.6f}) {
                d=std::min(d,arc(x,y,0,0,r,degrees(-45),degrees(45)));
                d=std::min(d,arc(x,y,0,0,r,degrees(135),degrees(225)));
            }
            break;
        case DeviceControlIcon::taskSwitch: {
            // A hook curling round from the lower right to an arrowhead at the upper right.
            d=arc(x,y,-0.5f,0.5f,6.5f,degrees(30),degrees(300));
            const float tx=-0.5f+6.5f*std::cos(degrees(300)),ty=0.5f+6.5f*std::sin(degrees(300));
            const float ux=-std::sin(degrees(300)),uy=std::cos(degrees(300));
            line(tx,ty,tx-3.6f*ux-2.8f*uy,ty-3.6f*uy+2.8f*ux);
            line(tx,ty,tx-3.6f*ux+2.8f*uy,ty-3.6f*uy-2.8f*ux);
            break;
        }
        case DeviceControlIcon::today:
            // A handheld seen from the front: its outline and the edges of its screen.
            d=std::fabs(box(x,y,-4.5f,-7.5f,4.5f,7.5f));
            line(-4.5f,-4.6f,4.5f,-4.6f);line(-4.5f,4.4f,4.5f,4.4f);
            break;
        case DeviceControlIcon::menu: {
            // A pull-down: a title bar with a small arrow cut out, over three lines.
            const std::array<std::array<float,2>,3> arrow{{{3.4f,-6.4f},{6.6f,-6.4f},{5,-4.6f}}};
            d=std::max(box(x,y,-7.5f,-7.5f,7.5f,-3.5f),-polygon(x,y,arrow));
            for(float row:{-0.5f,2.8f,6.1f})line(-6,row,6,row);
            break;
        }
        case DeviceControlIcon::phoneEnd: {
            // A handset with the power mark over its upper left.
            const float cx=8.4f,cy=-3.4f,r=10.8f;
            d=arc(x,y,cx,cy,r,degrees(105),degrees(165))-0.8f;
            for(float a:{degrees(105),degrees(165)}) {
                const float ex=cx+r*std::cos(a),ey=cy+r*std::sin(a);
                d=std::min(d,segment(x,y,ex,ey,ex-std::cos(a)*2.6f,ey-std::sin(a)*2.6f)-1.7f);
            }
            d=std::min(d,arc(x,y,-3.2f,-3.6f,3.6f,degrees(-60),degrees(240)));
            line(-3.2f,-8.4f,-3.2f,-4);
            break;
        }
        case DeviceControlIcon::calendarGrid:
            // A month grid, five columns by four rows.
            d=std::fabs(box(x,y,-7.5f,-6,7.5f,6));
            for(float gx:{-4.5f,-1.5f,1.5f,4.5f})line(gx,-6,gx,6);
            for(float gy:{-3.f,0.f,3.f})line(-7.5f,gy,7.5f,gy);
            break;
        default: break;
    }
    return d;
}

// Fine printed or moulded speckle, -0.5 to 0.5, on a half-unit grid.
float speckle(float x, float y) {
    uint32_t h=uint32_t(int(std::floor(x*2)))*73856093u^uint32_t(int(std::floor(y*2)))*19349663u;
    h^=h>>13;h*=0x5bd1e995u;h^=h>>15;
    return (h&1023u)/1023.f-0.5f;
}

// Float RGB image of the strip at device pixels; shapes are given in strip units.
class Canvas {
 public:
    Canvas(int width, int height, float scale)
        : w(int(std::lround(width*scale))), h(int(std::lround(height*scale))), s(scale), pixels(size_t(w)*h) {}
    float edge(float distance) const {return clamp01(0.5f-distance*s);}
    template <class Cover, class Colour>
    void paint(float x0, float y0, float x1, float y1, Cover cover, Colour colour) {
        if(turned) {
            // Turned a quarter anticlockwise: y runs left to right along the canvas, x up it.
            const float xa=std::max(x0,clipLeft),xb=std::min(x1,clipRight);
            const int X0=std::max(0,int(std::floor((y0+originY)*s))),X1=std::min(w,int(std::ceil((y1+originY)*s)));
            const int Y0=std::max(0,int(std::floor(-(xb+originX)*s))),Y1=std::min(h,int(std::ceil(-(xa+originX)*s)));
            for(int Y=Y0;Y<Y1;++Y)for(int X=X0;X<X1;++X) {
                const float x=-(Y+0.5f)/s-originX,y=(X+0.5f)/s-originY,c=cover(x,y);
                if(c<=0)continue;
                auto& p=pixels[size_t(Y)*w+X];p=mix(p,colour(x,y,p),std::min(c,1.f));
            }
            return;
        }
        const int X0=std::max(0,int(std::floor((std::max(x0,clipLeft)+originX)*s))),X1=std::min(w,int(std::ceil((std::min(x1,clipRight)+originX)*s)));
        const int Y0=std::max(0,int(std::floor((y0+originY)*s))),Y1=std::min(h,int(std::ceil((y1+originY)*s)));
        for(int Y=Y0;Y<Y1;++Y)for(int X=X0;X<X1;++X) {
            const float x=(X+0.5f)/s-originX,y=(Y+0.5f)/s-originY,c=cover(x,y);
            if(c<=0)continue;
            auto& p=pixels[size_t(Y)*w+X];p=mix(p,colour(x,y,p),std::min(c,1.f));
        }
    }
    int w, h;
    float s;
    float originX{0},originY{0};
    float clipLeft{-1e9f},clipRight{1e9f};
    // Upright, a pixel is at x=(X+0.5)/s-originX, y=(Y+0.5)/s-originY; turned, at
    // x=-(Y+0.5)/s-originX, y=(X+0.5)/s-originY.
    bool turned{false};
    std::vector<Rgb> pixels;
};

// Colours of a five-way: a raised outer rim, a dished face sloping down to the select pill.
struct NavigatorLook {
    Rgb seam, rimTop, rimBottom, faceTop, faceBottom, highlight;
    float rimWidth, shadow, dish, held;
    Rgb groove, pillTop, pillBottom, pillEdge;
};

// How far a five-way point belongs to the held directions, 0 to 1, blended softly across the
// diagonals; the hit test splits them hard along the same lines.
float navigatorHeld(const SDL_Rect& n, float x, float y, DeviceKeyMask pressed) {
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    const float dx=x-n.x-n.w*0.5f,dy=y-n.y-n.h*0.5f;
    const float across=(std::fabs(dx)*n.h-std::fabs(dy)*n.w)/std::hypot(float(n.w),float(n.h));
    const float sideways=clamp01(0.5f+across/6);
    return sideways*float(down(dx<0 ? keyIdLeft : keyIdRight))+(1-sideways)*float(down(dy<0 ? keyIdUp : keyIdDown));
}

void paintNavigator(Canvas& canvas, const DeviceControlProfile& profile, int ox, DeviceKeyMask pressed,
                    const NavigatorLook& look) {
    SDL_Rect nav=profile.navigator,pill=profile.select;
    nav.x+=ox;pill.x+=ox;
    const float corner=profile.navigatorCorner,pr=profile.selectCorner>0 ? profile.selectCorner : pill.h*0.5f;
    const float cy=nav.y+nav.h*0.5f;
    const float x0=nav.x-4,y0=nav.y-3,x1=nav.x+nav.w+4,y1=nav.y+nav.h+5;
    auto dn=[&](float x,float y) {return deviceRoundedDistance(nav,corner,x,y);};
    auto dp=[&](float x,float y) {return deviceRoundedDistance(pill,pr,x,y);};
    // Soft drop shadow and a dark seam round the ring.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return clamp01((2.5f-dn(x,y-1.8f))/5)*look.shadow;},
                 [](float,float,Rgb) {return Rgb{0,0,0};});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dn(x,y)-1.4f);},
                 [&](float,float,Rgb) {return look.seam;});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dn(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-nav.y)/nav.h),d=dn(x,y);
        Rgb c=mix(look.faceTop,look.faceBottom,t);
        // Raised bevelled rim rolling off at the outer edge, with a fine line where it meets the face.
        const float rim=clamp01(0.5f+(d+look.rimWidth)*canvas.s/1.5f);
        c=mix(c,mix(look.rimTop,look.rimBottom,t),rim);
        c=c*(1-0.25f*clamp01(1+d/1.2f))*(1-0.22f*canvas.edge(std::fabs(d+look.rimWidth)-0.35f));
        // The dish: its upper slope faces away from the light, the lower slope towards it.
        const float slope=std::pow(clamp01(1-(dp(x,y)-2)/10),1.5f)*(1-rim);
        c=c*(1+look.dish*slope*std::max(-1.f,std::min(1.f,(y-cy)/(nav.h*0.35f))));
        return c*(1-(1-look.held)*navigatorHeld(nav,x,y,pressed));
    });
    // A thin highlight along the top of the rim.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(dn(x,y)+0.7f)-0.35f)*0.6f*clamp01((cy-y)/(nav.h*0.5f))*
               (1-navigatorHeld(nav,x,y,pressed)*0.7f);
    },[&](float,float,Rgb) {return look.highlight;});
    // Groove round the pill-shaped select key; holding it presses it in.
    const bool held=(pressed&deviceKeyBit(keyIdSelect))!=0;
    const float sink=held ? 0.8f : 0;
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dp(x,y)-1.8f);},
                 [&](float,float y,Rgb) {return mix(look.groove,look.groove*1.6f,clamp01((y-pill.y)/pill.h));});
    auto pillDistance=[&](float x,float y) {return dp(x,y-sink)+0.3f;};
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(pillDistance(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-pill.y-sink)/pill.h);
        Rgb c=mix(look.pillTop,look.pillBottom,t);
        const float r=std::hypot((x-pill.x-pill.w*0.5f)/(pill.w*0.5f),(y-pill.y-sink-pill.h*0.3f)/(pill.h*0.5f));
        c=c*(1+0.12f*clamp01(1-r));
        // Held: darker, with a shadow under the groove's top edge.
        return held ? c*(0.5f+0.2f*clamp01(-pillDistance(x,y-1.5f)/3)) : c;
    });
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(pillDistance(x,y)+0.8f)-0.35f)*(held?0.15f:0.55f)*
               clamp01((pill.y+pill.h*0.5f-y)/(pill.h*0.5f));
    },[&](float,float,Rgb) {return look.pillEdge;});
}

void paintTxControls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto all=[&](float,float) {return 1.f;};
    auto shifted=[&](SDL_Rect r) {r.x+=int(ox);return r;};
    // Original vector artwork: a satin near-black face stepped down into a band below the screen.
    const float step=12;
    canvas.paint(0,0,width,H,all,[&](float x,float y,Rgb) {
        Rgb c=y<step ? mix(Rgb{27,30,39},Rgb{23,26,34},y/step)
                     : mix(Rgb{21,23,31},Rgb{12,13,18},(y-step)/(H-step));
        if(y>=step)c=c+Rgb{5,6,9}*std::exp(-std::pow((y-step-7)/6,2.f));
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.18f*t*t);
    });
    canvas.paint(0,step-1,width,step+2,[&](float,float y) {return canvas.edge(std::fabs(y-step+0.5f)-0.5f)*0.55f;},
                 [](float,float,Rgb) {return Rgb{60,66,80};});
    canvas.paint(0,step,width,step+3,[&](float,float y) {return canvas.edge(std::fabs(y-step-0.8f)-0.4f)*0.7f;},
                 [](float,float,Rgb) {return Rgb{6,7,10};});
    canvas.paint(0,H-2,width,H,[&](float,float y) {return canvas.edge(std::fabs(y-H+0.6f)-0.6f)*0.6f;},
                 [](float,float,Rgb) {return Rgb{38,42,53};});

    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(deviceNavigatorButton(profile,button))continue;
        const bool held=down(button.key);
        const SDL_Rect pocket=shifted(button.bounds);
        const float corner=deviceButtonCorner(profile,pocket);
        const float x0=pocket.x-2,y0=pocket.y-2,x1=pocket.x+pocket.w+2,y1=pocket.y+pocket.h+2;
        // Recessed pocket with a thin grey rim, lit along its lower lip.
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(pocket,corner,x,y));},
                     [&](float,float y,Rgb) {return mix(Rgb{3,3,5},Rgb{11,12,16},clamp01((y-pocket.y)/pocket.h));});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            return canvas.edge(std::fabs(deviceRoundedDistance(pocket,corner,x,y))-0.45f);
        },[&](float,float y,Rgb) {return mix(Rgb{36,39,48},Rgb{72,76,88},clamp01((y-pocket.y)/pocket.h));});
        // Black domed key; holding it presses it into the pocket.
        const float sink=held ? 0.8f : 0;
        SDL_Rect key{pocket.x+3,pocket.y+3,pocket.w-6,pocket.h-6};
        const float kcorner=corner-2.5f,kcx=key.x+key.w*0.5f,kcy=key.y+key.h*0.5f+sink;
        auto keyDistance=[&](float x,float y) {return deviceRoundedDistance(key,kcorner,x,y-sink);};
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(keyDistance(x,y-1.2f))*(held?0.3f:0.7f);},
                     [](float,float,Rgb) {return Rgb{0,0,0};});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(keyDistance(x,y));},
                     [&](float x,float y,Rgb) {
            const float r=std::hypot((x-kcx)/(key.w*0.5f),(y-kcy+key.h*0.3f)/(key.h*0.6f));
            Rgb c=Rgb{28,30,36}+Rgb{30,32,37}*std::pow(clamp01(1-r),2.f);
            c=mix(Rgb{9,10,13},c,clamp01(-keyDistance(x,y)/3.5f));
            // Held: darker, with an inner shadow under the pocket's top lip.
            return held ? c*(0.4f+0.25f*clamp01(-keyDistance(x,y-1.5f)/3)) : c;
        });
        // Thin lit edge around the key, strongest along the top.
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            return canvas.edge(std::fabs(keyDistance(x,y)+0.8f)-0.35f)*(held?0.15f:0.25f+0.35f*clamp01((kcy-y)/(key.h*0.5f)));
        },[](float,float,Rgb) {return Rgb{72,76,86};});
        const Rgb ink=held ? Rgb{84,88,98} : Rgb{168,173,182};
        canvas.paint(kcx-10,kcy-10,kcx+10,kcy+10,[&](float x,float y) {
            return canvas.edge(iconDistance(button.icon,x-kcx,y-kcy)-0.55f);
        },[&](float,float,Rgb) {return ink;});
    }

    // Chrome ring: a bright outer edge round a darker reflective face, then a dark groove
    // round a light silver select key.
    if(profile.navigator.w>0)
        paintNavigator(canvas,profile,ox,pressed,{Rgb{4,5,7},Rgb{238,241,246},Rgb{150,154,162},Rgb{58,61,68},
                                                  Rgb{112,116,124},Rgb{255,255,255},4,0.75f,0.3f,0.6f,
                                                  Rgb{5,6,8},Rgb{228,231,236},Rgb{150,154,162},Rgb{255,255,255}});
}

SDL_Texture* canvasTexture(SDL_Renderer* renderer, const Canvas& canvas) {
    auto* surface=SDL_CreateRGBSurfaceWithFormat(0,canvas.w,canvas.h,32,SDL_PIXELFORMAT_RGBA32);
    if(!surface)return nullptr;
    for(int y=0;y<canvas.h;++y) {
        auto* row=static_cast<Uint8*>(surface->pixels)+y*surface->pitch;
        for(int x=0;x<canvas.w;++x) {
            const auto& p=canvas.pixels[size_t(y)*canvas.w+x];
            row[x*4]=Uint8(std::lround(std::min(255.f,std::max(0.f,p.r))));
            row[x*4+1]=Uint8(std::lround(std::min(255.f,std::max(0.f,p.g))));
            row[x*4+2]=Uint8(std::lround(std::min(255.f,std::max(0.f,p.b))));
            row[x*4+3]=255;
        }
    }
    auto* texture=SDL_CreateTextureFromSurface(renderer,surface);
    if(texture)SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_NONE);
    SDL_FreeSurface(surface);
    return texture;
}

// Stroke capitals and digits for the keyboard labels: x from the glyph centre, y from the
// baseline, 7 units high.
float glyphDistance(char c, float x, float y) {
    float d=1e9f;
    auto line=[&](float ax,float ay,float bx,float by) {d=std::min(d,segment(x,y,ax,ay,bx,by));};
    switch(c) {
        case 'A': line(-2.6f,0,0,-7);line(0,-7,2.6f,0);line(-1.6f,-2.4f,1.6f,-2.4f);break;
        case 'B':
            line(-2.2f,0,-2.2f,-7);line(-2.2f,-7,0.2f,-7);line(-2.2f,-3.6f,0.6f,-3.6f);line(-2.2f,0,0.6f,0);
            d=std::min({d,arc(x,y,0.2f,-5.3f,1.7f,degrees(-90),degrees(90)),arc(x,y,0.6f,-1.8f,1.8f,degrees(-90),degrees(90))});
            break;
        case 'C': d=arc(x,y,0.3f,-3.5f,3.5f,degrees(45),degrees(315));break;
        case 'D':
            line(-2.2f,0,-2.2f,-7);line(-2.2f,-7,-0.6f,-7);line(-2.2f,0,-0.6f,0);
            d=std::min(d,arc(x,y,-0.6f,-3.5f,3.5f,degrees(-90),degrees(90)));
            break;
        case 'E': line(-2.2f,0,-2.2f,-7);line(-2.2f,-7,2.2f,-7);line(-2.2f,-3.6f,1.6f,-3.6f);line(-2.2f,0,2.2f,0);break;
        case 'F': line(-2.2f,0,-2.2f,-7);line(-2.2f,-7,2.2f,-7);line(-2.2f,-3.6f,1.6f,-3.6f);break;
        case 'I': line(0,0,0,-7);break;
        case 'L': line(-2,0,-2,-7);line(-2,0,2.2f,0);break;
        case 'M': line(-2.8f,0,-2.8f,-7);line(-2.8f,-7,0,-2.4f);line(0,-2.4f,2.8f,-7);line(2.8f,-7,2.8f,0);break;
        case 'N': line(-2.4f,0,-2.4f,-7);line(-2.4f,-7,2.4f,0);line(2.4f,0,2.4f,-7);break;
        case 'O': d=std::fabs(std::hypot(x/2.9f,(y+3.5f)/3.5f)-1)*2.9f;break;
        case 'P':
            line(-2.2f,0,-2.2f,-7);line(-2.2f,-7,0.2f,-7);line(-2.2f,-3.4f,0.2f,-3.4f);
            d=std::min(d,arc(x,y,0.2f,-5.2f,1.8f,degrees(-90),degrees(90)));
            break;
        case 'R':
            line(-2.2f,0,-2.2f,-7);line(-2.2f,-7,0.2f,-7);line(-2.2f,-3.4f,0.2f,-3.4f);line(-0.2f,-3.4f,2.4f,0);
            d=std::min(d,arc(x,y,0.2f,-5.2f,1.8f,degrees(-90),degrees(90)));
            break;
        case 'S':
            d=std::min(arc(x,y,0,-5.25f,1.75f,degrees(90),degrees(330)),arc(x,y,0,-1.75f,1.75f,degrees(270),degrees(510)));
            break;
        case 'T': line(-2.6f,-7,2.6f,-7);line(0,-7,0,0);break;
        case 'U': line(-2.4f,-7,-2.4f,-2.4f);line(2.4f,-7,2.4f,-2.4f);d=std::min(d,arc(x,y,0,-2.4f,2.4f,degrees(0),degrees(180)));break;
        case 'a': d=ring(x,y,-0.4f,-2.5f,2.5f);line(2.1f,-5.2f,2.1f,0);break;
        case 'b': d=ring(x,y,0.4f,-2.5f,2.5f);line(-2.1f,-7.4f,-2.1f,0);break;
        case 'c': d=arc(x,y,0.3f,-2.5f,2.5f,degrees(45),degrees(315));break;
        case '1': line(0.4f,-7,0.4f,0);line(-1.6f,-5.4f,0.4f,-7);break;
        case '2': {
            const float cx=0,cy=-5,r=2;
            d=arc(x,y,cx,cy,r,degrees(180),degrees(390));
            line(cx+r*std::cos(degrees(30)),cy+r*std::sin(degrees(30)),-2.2f,0);line(-2.2f,0,2.4f,0);
            break;
        }
        case '3':
            d=std::min(arc(x,y,0,-5.2f,1.8f,degrees(200),degrees(450)),arc(x,y,0,-1.8f,1.9f,degrees(270),degrees(520)));
            break;
        default: break;
    }
    return d;
}
float textDistance(const char* text, float x, float y) {
    const float advance=6.2f;
    const size_t n=std::strlen(text);
    float d=1e9f;
    for(size_t i=0;i<n;++i)d=std::min(d,glyphDistance(text[i],x-(i-(n-1)*0.5f)*advance,y));
    return d;
}

void paintE2Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto all=[&](float,float) {return 1.f;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    // Original vector artwork: brushed silver face under the screen glass, stepped down into a
    // slightly darker band that holds the keys.
    const float step=13;
    canvas.paint(0,0,width,H,all,[&](float x,float y,Rgb) {
        Rgb c=y<step ? mix(Rgb{186,189,194},Rgb{174,178,183},y/step)
                     : mix(Rgb{166,170,176},Rgb{116,120,127},std::pow((y-step)/(H-step),1.3f));
        if(y>=step)c=c+Rgb{14,14,14}*std::exp(-std::pow((y-step-3)/4,2.f));
        c=c+Rgb{3,3,3}*std::sin(y*9.1f+std::sin(x*0.37f)*0.6f);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.16f*t*t);
    });
    // Lip of the screen glass, then the step down to the band.
    canvas.paint(0,0,width,3,[&](float,float y) {return canvas.edge(y-1.2f);},[](float,float,Rgb) {return Rgb{46,48,52};});
    canvas.paint(0,0,width,4,[&](float,float y) {return canvas.edge(std::fabs(y-1.9f)-0.4f)*0.8f;},
                 [](float,float,Rgb) {return Rgb{236,238,241};});
    canvas.paint(0,step-1,width,step+2,[&](float,float y) {return canvas.edge(std::fabs(y-step+0.5f)-0.45f)*0.8f;},
                 [](float,float,Rgb) {return Rgb{240,242,245};});
    canvas.paint(0,step,width,step+3,[&](float,float y) {return canvas.edge(std::fabs(y-step-0.7f)-0.4f)*0.6f;},
                 [](float,float,Rgb) {return Rgb{104,108,116};});
    canvas.paint(0,H-3,width,H,[&](float,float y) {return canvas.edge(std::fabs(y-H+0.8f)-0.8f)*0.55f;},
                 [](float,float,Rgb) {return Rgb{84,88,95};});

    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(deviceNavigatorButton(profile,button))continue;
        const bool held=down(button.key);
        const SDL_Rect key=shifted(button.bounds);
        const float corner=deviceButtonCorner(profile,key),sink=held ? 0.7f : 0;
        const float x0=key.x-4,y0=key.y-4,x1=key.x+key.w+4,y1=key.y+key.h+6;
        const float kcx=key.x+key.w*0.5f,kcy=key.y+key.h*0.5f+sink;
        auto d=[&](float x,float y) {return deviceRoundedDistance(key,corner,x,y);};
        // Soft shadow and a dark seam round the key.
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return clamp01((2-d(x,y-1.4f))/4)*(held?0.15f:0.3f);},
                     [](float,float,Rgb) {return Rgb{30,32,36};});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y)-1.1f);},
                     [](float,float,Rgb) {return Rgb{78,81,87};});
        // Bright silver rim, lit along the top, round a grey face.
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float,float y,Rgb) {
            const Rgb c=mix(Rgb{246,247,249},Rgb{156,160,166},clamp01((y-key.y)/key.h));
            return held ? c*0.82f : c;
        });
        auto face=[&](float x,float y) {return d(x,y-sink)+1.8f;};
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(face(x,y));},[&](float x,float y,Rgb) {
            const float t=clamp01((y-key.y-sink)/key.h);
            Rgb c=mix(Rgb{164,168,174},Rgb{136,140,147},t);
            const float r=std::hypot((x-kcx)/(key.w*0.45f),(y-key.y-sink-key.h*0.7f)/(key.h*0.35f));
            c=c+Rgb{14,14,15}*std::pow(clamp01(1-r),2.f);
            c=mix(Rgb{118,122,128},c,clamp01(-face(x,y)/2));
            // Held: darker, with a shadow under the rim's top edge.
            return held ? c*(0.7f+0.12f*clamp01(-face(x,y-1.5f)/3)) : c;
        });
        const Rgb ink=held ? Rgb{40,43,48} : Rgb{48,51,57};
        canvas.paint(kcx-11,kcy-11,kcx+11,kcy+11,[&](float x,float y) {
            return canvas.edge(iconDistance(button.icon,(x-kcx)/1.12f,(y-kcy)/1.12f)*1.12f-0.7f);
        },[&](float,float,Rgb) {return ink;});
    }

    // Polished silver five-way with a light silver pill in a dark groove.
    if(profile.navigator.w>0)
        paintNavigator(canvas,profile,ox,pressed,{Rgb{78,81,87},Rgb{248,249,251},Rgb{140,144,151},Rgb{150,154,161},
                                                  Rgb{236,238,241},Rgb{255,255,255},5,0.35f,0.12f,0.7f,
                                                  Rgb{58,61,68},Rgb{232,234,238},Rgb{174,178,184},Rgb{255,255,255}});
}

// Colours of a light silver key sitting in a dark outline groove.
struct SilverKeyLook {
    Rgb groove, faceTop, faceBottom, sheen, lip, ink, inkHeld;
    float grooveWidth, held;
    // How much the face darkens from its centre to its edge, for a domed cap; 0 for flat.
    float dome{0};
};

// A raised silver key of any rounded shape: a dark groove round it, a bright lip on the body
// below the groove, a lit face and its icon. Held keys sink and darken. inset draws the key
// that many units inside its rectangle on every side.
void paintSilverKey(Canvas& canvas, const SDL_Rect& key, float corner, bool held, DeviceControlIcon icon,
                    float iconScale, const SilverKeyLook& look, bool drawIcon=true, float inset=0) {
    const float sink=held ? 0.7f : 0,gw=look.grooveWidth;
    const float x0=key.x-gw-4,y0=key.y-gw-4,x1=key.x+key.w+gw+4,y1=key.y+key.h+gw+6;
    const float kcx=key.x+key.w*0.5f,kcy=key.y+key.h*0.5f+sink;
    auto d=[&](float x,float y) {return deviceRoundedDistance(key,corner,x,y)+inset;};
    // Bright lip where the body curves into the groove, strongest underneath.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(d(x,y)-gw-0.6f)-0.6f)*clamp01(0.15f+0.85f*(y-key.y)/key.h);
    },[&](float,float,Rgb) {return look.lip;});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y)-gw);},
                 [&](float,float,Rgb) {return look.groove;});
    // Face: lit along the top, a soft sheen across its middle, darkening into the groove.
    auto face=[&](float x,float y) {return d(x,y-sink);};
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(face(x,y)+0.3f);},[&](float x,float y,Rgb) {
        const float t=clamp01((y-key.y-sink)/key.h);
        Rgb c=mix(look.faceTop,look.faceBottom,t);
        const float r=std::hypot((x-kcx)/(key.w*0.5f),(y-key.y-sink-key.h*0.35f)/(key.h*0.45f));
        c=c+look.sheen*std::pow(clamp01(1-r),1.5f);
        if(look.dome>0) {
            // Lit from above: brightest a little over the centre, falling off towards the edges.
            const float rx=(x-kcx)/(key.w*0.5f-inset),ry=(y-kcy+key.h*0.12f)/(key.h*0.5f-inset);
            c=c*(1+look.dome*(0.3f-clamp01(rx*rx*0.6f+ry*ry)));
        }
        c=mix(c*0.72f,c,clamp01(-face(x,y)/2.2f));
        // Held: darker, with a shadow under the groove's top edge.
        return held ? c*(look.held+0.12f*clamp01(-face(x,y-1.6f)/3)) : c;
    });
    // Fine highlight just inside the top edge.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(face(x,y)+1.1f)-0.35f)*(held?0.15f:0.6f)*clamp01((kcy-y)/(key.h*0.5f));
    },[](float,float,Rgb) {return Rgb{252,253,255};});
    if(!drawIcon)return;
    const Rgb ink=held ? look.inkHeld : look.ink;
    const float reach=11*iconScale;
    canvas.paint(kcx-reach,kcy-reach,kcx+reach,kcy+reach,[&](float x,float y) {
        return canvas.edge(iconDistance(icon,(x-kcx)/iconScale,(y-kcy)/iconScale)*iconScale-0.65f*iconScale);
    },[&](float,float,Rgb) {return ink;});
}

// Original Zire 72 body: graphite-tinted satin silver. The Zire 72s is plain silver.
const Rgb zire72Body{126,128,137};

void paintZire72Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto all=[&](float,float) {return 1.f;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    // Satin body under the silkscreen glass, a little darker towards the bottom and the sides.
    canvas.paint(0,0,width,H,all,[&](float x,float y,Rgb) {
        Rgb c=mix(zire72Body*1.06f,zire72Body*0.8f,std::pow(y/H,1.2f));
        c=c+Rgb{12,12,14}*std::exp(-std::pow((y-10)/5,2.f));
        c=c+Rgb{2.5f,2.5f,2.5f}*std::sin(y*8.3f+std::sin(x*0.29f)*0.7f);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.2f*t*t);
    });
    // The bright chamfer of the glass bezel, then its shadow.
    canvas.paint(0,0,width,3,[&](float,float y) {return canvas.edge(y-1);},[](float,float,Rgb) {return Rgb{40,43,50};});
    canvas.paint(0,0,width,8,[&](float,float y) {return canvas.edge(std::fabs(y-3.8f)-2.6f);},
                 [](float,float,Rgb) {return Rgb{226,231,239};});
    canvas.paint(0,0,width,8,[&](float,float y) {return canvas.edge(std::fabs(y-2)-0.6f)*0.8f;},
                 [](float,float,Rgb) {return Rgb{252,253,255};});
    canvas.paint(0,5,width,9,[&](float,float y) {return canvas.edge(std::fabs(y-6.8f)-0.5f)*0.4f;},
                 [](float,float,Rgb) {return Rgb{70,75,88};});
    canvas.paint(0,H-3,width,H,[&](float,float y) {return canvas.edge(std::fabs(y-H+0.8f)-0.8f)*0.5f;},
                 [](float,float,Rgb) {return Rgb{72,78,92};});

    const SilverKeyLook keys{Rgb{30,33,42},Rgb{216,220,228},Rgb{168,173,184},Rgb{12,12,13},Rgb{226,231,240},
                             Rgb{44,47,56},Rgb{36,38,46},1.7f,0.72f};
    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(deviceNavigatorButton(profile,button))continue;
        const SDL_Rect key=shifted(button.bounds);
        paintSilverKey(canvas,key,deviceButtonCorner(profile,key),down(button.key),button.icon,1.0f,keys);
    }

    // Silver rounded-square five-way: a raised outer rim falling inwards to a light
    // rounded-rectangle select key.
    if(profile.navigator.w>0)
        paintNavigator(canvas,profile,ox,pressed,{Rgb{30,33,42},Rgb{240,243,249},Rgb{160,167,182},Rgb{118,125,140},
                                                  Rgb{186,192,204},Rgb{255,255,255},8,0.45f,0.3f,0.72f,
                                                  Rgb{34,37,46},Rgb{214,218,226},Rgb{164,169,180},Rgb{250,251,253}});
    // A dark step where the rim drops to the inner face.
    if(profile.navigator.w>0) {
        SDL_Rect nav=profile.navigator;nav.x+=ox;
        const float inner=profile.navigatorCorner-8;
        const SDL_Rect step{nav.x+8,nav.y+8,nav.w-16,nav.h-16};
        canvas.paint(nav.x,nav.y,nav.x+nav.w,nav.y+nav.h,[&](float x,float y) {
            return canvas.edge(std::fabs(deviceRoundedDistance(step,inner,x,y))-0.5f)*
                   (0.35f+0.4f*clamp01((nav.y+nav.h-y)/nav.h));
        },[](float,float,Rgb) {return Rgb{44,48,60};});
    }
}

// The m515's metal colour, whether its keys are black (silver otherwise) and the width of the dark
// ring round each app key.
struct M515Look {
    Rgb body;
    bool blackKeys;
    float ring;
};
// m515: satin silver metal with a faint mauve tint. m500: blue-grey silver with black keys.
// WorkPad c500: black with black keys. m505: a lighter, plain silver with thinner rings. m520:
// darker gunmetal.
const M515Look m515Look{Rgb{170,166,174},false,3.8f},m500Look{Rgb{158,163,172},true,3.8f},
               c500Look{Rgb{58,59,63},true,3.8f},m505Look{Rgb{180,181,184},false,3.f},
               m520Look{Rgb{136,138,144},false,3.8f};

void paintM515Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                       const M515Look& look515) {
    const Rgb body=look515.body;
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto all=[&](float,float) {return 1.f;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    // Satin silver metal, lit from above.
    canvas.paint(0,0,width,H,all,[&](float x,float y,Rgb) {
        Rgb c=mix(body*1.04f,body*0.78f,std::pow(y/H,1.1f));
        c=c+Rgb{2,2,2}*std::sin(y*7.7f+std::sin(x*0.31f)*0.8f);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.22f*t*t);
    });
    // Lower edge of the silkscreen bezel.
    canvas.paint(0,0,width,4,[&](float,float y) {return canvas.edge(y-1.4f);},[](float,float,Rgb) {return Rgb{62,60,66};});
    canvas.paint(0,0,width,6,[&](float,float y) {return canvas.edge(std::fabs(y-2.6f)-1)*0.85f;},
                 [](float,float,Rgb) {return Rgb{226,224,230};});

    // Each key is a silver or black dome in a dark ring; the ring's outer edge is the hit area.
    const SilverKeyLook silver{Rgb{24,24,28},Rgb{224,222,228},Rgb{160,158,166},Rgb{18,18,18},Rgb{214,212,220},
                               Rgb{40,40,46},Rgb{30,30,36},look515.ring,0.7f};
    const SilverKeyLook black{Rgb{16,16,18},Rgb{78,78,84},Rgb{34,34,38},Rgb{12,12,13},Rgb{214,212,220},
                              Rgb{206,208,212},Rgb{130,132,136},look515.ring,0.6f};
    const SilverKeyLook& keys=look515.blackKeys ? black : silver;
    // The scroll keys sit in thinner rings.
    SilverKeyLook scroll=keys;
    scroll.grooveWidth=2.2f;scroll.groove=Rgb{52,51,58};
    auto paintRound=[&](const DeviceButton& button,bool icon) {
        const SDL_Rect hit=shifted(button.bounds);
        const auto& look=icon ? keys : scroll;
        const int g=int(look.grooveWidth+0.5f)+(icon ? 0 : 1);
        const SDL_Rect dome{hit.x+g,hit.y+g,hit.w-2*g,hit.h-2*g};
        paintSilverKey(canvas,dome,dome.w*0.5f,down(button.key),button.icon,1.5f,look,icon);
    };
    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(button.key==keyIdUp || button.key==keyIdDown)continue;
        paintRound(button,true);
    }

    // Scroll keys: two plain domes stacked in a recessed pill housing.
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        if(profile.buttons[i].key==keyIdUp)up=&profile.buttons[i];
        if(profile.buttons[i].key==keyIdDown)dn=&profile.buttons[i];
    }
    if(up && dn) {
        const SDL_Rect a=shifted(up->bounds),b=shifted(dn->bounds);
        const SDL_Rect housing{a.x-5,a.y-5,a.w+10,b.y+b.h-a.y+10};
        const float hr=housing.w*0.5f;
        auto dh=[&](float x,float y) {return deviceRoundedDistance(housing,hr,x,y);};
        const float x0=housing.x-4,y0=housing.y-3,x1=housing.x+housing.w+4,y1=housing.y+housing.h+4;
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            return canvas.edge(std::fabs(dh(x,y)-1.2f)-0.6f)*clamp01(0.2f+0.8f*(y-housing.y)/housing.h);
        },[](float,float,Rgb) {return Rgb{222,220,228};});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dh(x,y));},[&](float,float y,Rgb) {
            const Rgb c=mix(Rgb{104,102,110},Rgb{146,144,152},clamp01((y-housing.y)/housing.h));
        return look515.blackKeys ? mix(c,body,0.5f)*0.8f : c;
        });
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(std::fabs(dh(x,y))-0.5f)*0.7f;},
                     [](float,float,Rgb) {return Rgb{60,59,66};});
        paintRound(*up,false);
        paintRound(*dn,false);
    }
}

// The peanut-shaped IIIx scroll rocker: two round lobes joined by a narrower waist.
float iiixRocker(float x, float y, float cx, float top, float bottom, float grow) {
    const float r=15+grow,waist=8.5f+grow;
    const float a=std::hypot(x-cx,y-top)-r,b=std::hypot(x-cx,y-bottom)-r,c=segment(x,y,cx,top,cx,bottom)-waist;
    // Smooth union rounds the waist into the lobes.
    const float k=9,m=std::min(a,b),h=std::max(k-std::fabs(m-c),0.f)/k;
    return std::min(m,c)-h*h*k*0.25f;
}

// The IIIx and IIIc teal power key, with a small sun for the backlight.
void paintTealPower(Canvas& canvas, const DeviceControlProfile& profile, const DeviceButton* power, int ox,
                    DeviceKeyMask pressed) {
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    const SDL_Rect r=shifted(power->bounds);
    const bool held=down(keyIdPower);
    const float corner=deviceButtonCorner(profile,*power),sink=held ? 0.8f : 0;
    auto dp=[&](float x,float y) {return deviceRoundedDistance(r,corner,x,y);};
    const float x0=r.x-3,y0=r.y-3,x1=r.x+r.w+3,y1=r.y+r.h+4;
    const float cx=r.x+r.w*0.5f,cy=r.y+r.h*0.38f+sink;
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dp(x,y)-1.2f);},[](float,float,Rgb) {return Rgb{16,17,16};});
    auto face=[&](float x,float y) {return dp(x,y-sink)+0.2f;};
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(face(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-r.y-sink)/r.h);
        Rgb c=mix(Rgb{44,170,150},Rgb{22,118,104},t);
        c=c+Rgb{30,30,30}*std::pow(clamp01(1-std::fabs(x-cx+1.5f)/4),2.f)*(1-t);
        c=mix(c*0.7f,c,clamp01(-face(x,y)/1.6f));
        return held ? c*(0.6f+0.15f*clamp01(-face(x,y-1.5f)/3)) : c;
    });
    const Rgb ink=held ? Rgb{40,110,98} : Rgb{150,220,206};
    canvas.paint(cx-5,cy-5,cx+5,cy+5,[&](float x,float y) {
        float d=ring(x,y,cx,cy,1.5f)-0.5f;
        for(int n=0;n<8;++n) {
            const float c=std::cos(degrees(45*n)),sn=std::sin(degrees(45*n));
            d=std::min(d,segment(x,y,cx+2.9f*c,cy+2.9f*sn,cx+4*c,cy+4*sn)-0.4f);
        }
        return canvas.edge(d);
    },[&](float,float,Rgb) {return ink;});
}

// IIIx-family plastic and keys: the body, the ring round each app key (dark pocket or raised
// collar), the light catching rims, the key and rocker domes (base plus highlight), the groove
// round the rocker and the printed icons.
struct IIIxLook {
    Rgb body;
    Rgb pocketTop{24,26,25},pocketBottom{38,41,39},lip{104,109,105},rockerLip{100,105,101};
    Rgb key{50,54,52},keyLight{34,36,35},keyEdge{30,32,31},keyRim{116,121,117};
    Rgb rocker{54,58,56},rockerLight{36,38,37},rockerRim{120,125,121},groove{16,17,16},chevron{118,123,119};
    Rgb ink{196,200,194},inkHeld{110,114,110};
};
// Body plastic: IIIx dark charcoal, IIIe the same a hair warmer, IIIxe a faintly cooler slate.
const IIIxLook iiixLook{Rgb{60,64,61}},iiieLook{Rgb{67,64,57}},iiixeLook{Rgb{61,65,68}};
// Palm III: lighter blue-grey plastic, the keys and rocker the body's grey in raised collars a
// shade darker, with white print.
const IIIxLook palmIIILook{Rgb{100,106,110},Rgb{70,75,79},Rgb{86,92,96},Rgb{150,156,160},Rgb{146,152,156},
                           Rgb{90,96,100},Rgb{44,46,47},Rgb{60,64,67},Rgb{164,170,174},
                           Rgb{94,100,104},Rgb{44,46,47},Rgb{166,172,176},Rgb{46,50,53},Rgb{156,162,166},
                           Rgb{232,236,236},Rgb{140,146,148}};

void paintIIIxControls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                       const IIIxLook& look) {
    const Rgb body=look.body;
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto all=[&](float,float) {return 1.f;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    // Textured plastic, lit from above.
    canvas.paint(0,0,width,H,all,[&](float x,float y,Rgb) {
        Rgb c=mix(body*1.08f,body*0.78f,std::pow(y/H,1.2f));
        c=c+Rgb{7,7,7}*speckle(x,y);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.16f*t*t);
    });
    // The lower edge of the screen window, then the rounded lip of the bezel.
    canvas.paint(0,0,width,3,[&](float,float y) {return canvas.edge(y-1.2f);},[](float,float,Rgb) {return Rgb{18,19,18};});
    canvas.paint(0,0,width,9,[&](float,float y) {return canvas.edge(std::fabs(y-3.6f)-1.2f)*0.55f;},
                 [&](float,float,Rgb) {return look.lip;});

    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(button.key==keyIdUp || button.key==keyIdDown || button.key==keyIdPower)continue;
        const bool held=down(button.key);
        // Dark oval pocket, the hit area, lit along its lower outer lip.
        const SDL_Rect pocket=shifted(button.bounds);
        const float corner=deviceButtonCorner(profile,button);
        auto dp=[&](float x,float y) {return deviceRoundedDistance(pocket,corner,x,y);};
        const float x0=pocket.x-3,y0=pocket.y-3,x1=pocket.x+pocket.w+3,y1=pocket.y+pocket.h+4;
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            return canvas.edge(std::fabs(dp(x,y)-0.9f)-0.7f)*clamp01((y-pocket.y)/pocket.h-0.15f)*0.8f;
        },[&](float,float,Rgb) {return look.lip;});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dp(x,y));},[&](float x,float y,Rgb) {
            return mix(look.pocketTop,look.pocketBottom,clamp01((y-pocket.y)/pocket.h))+Rgb{4,4,4}*speckle(x,y);
        });
        // Grey dome; holding it presses it into the pocket.
        const float sink=held ? 0.8f : 0;
        const SDL_Rect key{pocket.x+5,pocket.y+4,pocket.w-10,pocket.h-8};
        const float kcorner=std::min(key.w,key.h)*0.5f,kcx=key.x+key.w*0.5f,kcy=key.y+key.h*0.5f+sink;
        auto dk=[&](float x,float y) {return deviceRoundedDistance(key,kcorner,x,y-sink);};
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dk(x,y-1.6f))*(held?0.3f:0.75f);},
                     [](float,float,Rgb) {return Rgb{8,9,8};});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dk(x,y));},[&](float x,float y,Rgb) {
            const float r=std::hypot((x-kcx+key.w*0.12f)/(key.w*0.5f),(y-kcy+key.h*0.22f)/(key.h*0.55f));
            Rgb c=look.key+look.keyLight*std::pow(clamp01(1-r),1.6f)+Rgb{3,3,3}*speckle(x,y);
            c=mix(look.keyEdge,c,clamp01(-dk(x,y)/3));
            // Held: darker, with a shadow under the pocket's top lip.
            return held ? c*(0.55f+0.2f*clamp01(-dk(x,y-1.8f)/3)) : c;
        });
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            return canvas.edge(std::fabs(dk(x,y)+0.8f)-0.35f)*(held?0.1f:0.45f)*clamp01((kcy-y)/(key.h*0.5f));
        },[&](float,float,Rgb) {return look.keyRim;});
        const Rgb ink=held ? look.inkHeld : look.ink;
        const float k=1.65f,reach=11*k;
        canvas.paint(kcx-reach,kcy-reach,kcx+reach,kcy+reach,[&](float x,float y) {
            return canvas.edge(iconDistance(button.icon,(x-kcx)/k,(y-kcy)/k)*k-0.6f*k);
        },[&](float,float,Rgb) {return ink;});
    }

    // Scroll rocker: one peanut-shaped key in a matching groove, its top lobe rocking up and its
    // bottom lobe down.
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;const DeviceButton* power=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        if(profile.buttons[i].key==keyIdUp)up=&profile.buttons[i];
        if(profile.buttons[i].key==keyIdDown)dn=&profile.buttons[i];
        if(profile.buttons[i].key==keyIdPower)power=&profile.buttons[i];
    }
    if(up && dn) {
        const SDL_Rect a=shifted(up->bounds),b=shifted(dn->bounds);
        const float cx=a.x+a.w*0.5f,top=a.y+15.5f,bottom=b.y+b.h-15.5f,split=b.y;
        const bool upHeld=down(keyIdUp),dnHeld=down(keyIdDown);
        auto dr=[&](float x,float y,float grow) {return iiixRocker(x,y,cx,top,bottom,grow);};
        // How far a point belongs to the held lobe, blended across the waist.
        auto heldAt=[&](float y) {
            const float t=clamp01(0.5f+(y-split)/6);
            return (1-t)*float(upHeld)+t*float(dnHeld);
        };
        const float x0=cx-22,y0=a.y-2,x1=cx+22,y1=b.y+b.h+2;
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            return canvas.edge(std::fabs(dr(x,y,1.2f))-0.6f)*clamp01((y-a.y)/(b.y+b.h-a.y))*0.7f;
        },[&](float,float,Rgb) {return look.rockerLip;});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dr(x,y,0.4f));},[&](float,float,Rgb) {return look.groove;});
        auto face=[&](float x,float y) {return dr(x,y-0.7f*heldAt(y),-1.4f);};
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(face(x,y));},[&](float x,float y,Rgb) {
            // Each lobe is domed with its own highlight; the waist dips.
            const float ly=y<split ? top : bottom;
            const float r=std::hypot((x-cx+3)/15,(y-ly+5)/15);
            Rgb c=look.rocker+look.rockerLight*std::pow(clamp01(1-r),1.6f)+Rgb{3,3,3}*speckle(x,y);
            c=c*(1-0.25f*std::exp(-std::pow((y-split)/5,2.f)));
            c=mix(look.keyEdge,c,clamp01(-face(x,y)/3));
            return c*(1-0.42f*heldAt(y));
        });
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            const float ly=y<split ? top : bottom;
            return canvas.edge(std::fabs(face(x,y)+0.8f)-0.35f)*0.45f*clamp01((ly-y)/10)*(1-0.8f*heldAt(y));
        },[&](float,float,Rgb) {return look.rockerRim;});
        // Small moulded chevrons on the lobes.
        for(int i=0;i<2;++i) {
            const float dir=i ? 1 : -1,yy=(i ? bottom : top)+dir*6.5f+0.7f*float(i ? dnHeld : upHeld);
            canvas.paint(cx-5,yy-4,cx+5,yy+4,[&](float x,float y) {
                return canvas.edge(std::min(segment(x,y,cx-2.6f,yy-dir*1.3f,cx,yy+dir*1.3f),
                                            segment(x,y,cx+2.6f,yy-dir*1.3f,cx,yy+dir*1.3f))-0.5f)*0.6f;
            },[&](float,float,Rgb) {return look.chevron;});
        }
    }

    // Teal power key at the far left.
    if(power)paintTealPower(canvas,profile,power,ox,pressed);
}

// A face with keys sunk in recesses, lit from above: its colour, the light along the bezel
// chamfer and recess edges, the recess walls in shadow and lit, and the flake in the finish.
// edge is a body colour round the face's sides and bottom, edgeWidth units wide (none at 0);
// plainScroll leaves the dimples off the scroll keys.
struct RecessFaceLook {
    Rgb face, chamfer, chamferHighlight, chamferShadow, bezel, foot, rollover, wallDark, wallLit, lip;
    float flake, sheen;
    Rgb edge{};
    float edgeWidth{0};
    bool plainScroll{false};
};
// Palm m125: blue-grey metallic face with a fine flake.
const RecessFaceLook m125Look{Rgb{148,155,168},Rgb{222,227,236},Rgb{252,253,255},Rgb{74,80,92},Rgb{34,37,43},
                              Rgb{40,43,50},Rgb{236,240,248},Rgb{58,63,74},Rgb{204,210,222},Rgb{244,247,252},7,12};
// Palm m100: charcoal plastic with a faint texture; dimmer light on the recess edges; plain
// scroll keys.
const RecessFaceLook m100Look{Rgb{66,68,72},Rgb{112,116,122},Rgb{140,144,150},Rgb{30,31,34},Rgb{18,19,21},
                              Rgb{22,23,25},Rgb{118,122,128},Rgb{20,21,24},Rgb{92,96,102},Rgb{132,136,142},6,5,
                              Rgb{},0,true};
// Palm m130: a pale, nearly white silver face in a blue body.
const RecessFaceLook m130Look{Rgb{208,212,218},Rgb{236,239,244},Rgb{253,254,255},Rgb{110,116,128},Rgb{34,38,46},
                              Rgb{42,46,56},Rgb{246,248,252},Rgb{84,90,102},Rgb{222,226,234},Rgb{250,251,254},5,10,
                              Rgb{58,104,150},5};
// Palm m105: the m100's plastic a step lighter.
const RecessFaceLook m105Look{Rgb{94,96,100},Rgb{126,130,136},Rgb{152,156,162},Rgb{36,37,40},Rgb{18,19,21},
                              Rgb{26,27,30},Rgb{130,134,140},Rgb{24,25,28},Rgb{104,108,114},Rgb{144,148,154},6,5,
                              Rgb{},0,true};
// Palm V: darker, warmer pewter. Vx: lighter, neutral silver.
const RecessFaceLook vLook{Rgb{124,118,111},Rgb{196,190,182},Rgb{236,232,226},Rgb{70,66,62},Rgb{36,34,32},
                           Rgb{50,47,44},Rgb{214,208,200},Rgb{54,51,48},Rgb{180,174,166},Rgb{226,221,214},4,9};
const RecessFaceLook vxLook{Rgb{174,177,182},Rgb{226,228,232},Rgb{252,253,255},Rgb{92,94,100},Rgb{40,42,46},
                           Rgb{60,62,66},Rgb{240,242,246},Rgb{70,72,78},Rgb{214,216,222},Rgb{248,249,252},4,10};

// A recess in a face of any shape d (negative inside), from top to bottom: its upper wall in
// shadow, its lower wall lit, a bright lip along the bottom edge.
template <class Distance>
void paintRecess(Canvas& canvas, const RecessFaceLook& look, float x0, float y0, float x1, float y1, float top,
                 float bottom, Distance d) {
    // The face rolling over into the recess catches light along the top.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(d(x,y)-0.6f)-0.5f)*0.55f*clamp01(1-(y-top)/(bottom-top)*1.6f);
    },[&](float,float,Rgb) {return look.rollover;});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-top)/(bottom-top)),lit=t*t*(3-2*t);
        Rgb c=mix(look.wallDark,look.wallLit,clamp01((lit-0.25f)/0.65f));
        // The wall darkens down towards the floor.
        c=c*(1-0.3f*clamp01(-d(x,y)/7));
        return c+Rgb{5,5,6}*speckle(x,y);
    });
    // A bright lip along the lower edge where the wall meets the face.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(d(x,y)+0.9f)-0.45f)*clamp01(((y-top)/(bottom-top)-0.55f)*2.6f);
    },[&](float,float,Rgb) {return look.lip;});
}

// A black matte key of shape d at rest (negative inside), in a recess: a dark gap round it, a
// domed face lit from the upper left and a fine edge highlight along the top. Held keys sink and
// darken. Returns nothing; icons go on top.
template <class Distance>
void paintBlackKey(Canvas& canvas, const SDL_Rect& key, bool held, Distance d) {
    const float sink=held ? 0.8f : 0;
    const float x0=key.x-3,y0=key.y-3,x1=key.x+key.w+3,y1=key.y+key.h+4;
    const float kcx=key.x+key.w*0.5f,kcy=key.y+key.h*0.5f+sink;
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y)-1.5f);},
                 [](float,float,Rgb) {return Rgb{12,13,15};});
    auto face=[&](float x,float y) {return d(x,y-sink);};
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(face(x,y));},[&](float x,float y,Rgb) {
        const float r=std::hypot((x-kcx+key.w*0.12f)/(key.w*0.55f),(y-kcy+key.h*0.24f)/(key.h*0.6f));
        Rgb c=Rgb{36,37,40}+Rgb{36,37,41}*std::pow(clamp01(1-r),1.7f)+Rgb{3,3,3}*speckle(x,y);
        c=mix(Rgb{18,19,21},c,clamp01(-face(x,y)/3.2f));
        // Held: darker, with a shadow under the recess's top edge.
        return held ? c*(0.55f+0.2f*clamp01(-face(x,y-1.8f)/3)) : c;
    });
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(face(x,y)+0.8f)-0.35f)*(held?0.12f:0.5f)*clamp01((kcy-y)/(key.h*0.5f));
    },[](float,float,Rgb) {return Rgb{118,122,130};});
}

// Two round lobes joined by a narrower waist, for the m125 scroll well.
float m125Peanut(float x, float y, float cx, float top, float bottom, float r, float waist) {
    const float a=std::hypot(x-cx,y-top)-r,b=std::hypot(x-cx,y-bottom)-r,c=segment(x,y,cx,top,cx,bottom)-waist;
    // Smooth union rounds the waist into the lobes.
    const float k=10,m=std::min(a,b),h=std::max(k-std::fabs(m-c),0.f)/k;
    return std::min(m,c)-h*h*k*0.25f;
}

// App keys: a rounded pocket, the hit area, with a black key inset units in and a light icon
// scaled by k.
void paintRecessedAppKeys(Canvas& canvas, const DeviceControlProfile& profile, int ox, DeviceKeyMask pressed,
                          const RecessFaceLook& look, int inset=6, float k=1.22f) {
    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(button.key==keyIdUp || button.key==keyIdDown)continue;
        const bool held=(pressed&deviceKeyBit(button.key))!=0;
        SDL_Rect pocket=button.bounds;pocket.x+=ox;
        const float pr=deviceButtonCorner(profile,button);
        auto dp=[&](float x,float y) {return deviceRoundedDistance(pocket,pr,x,y);};
        paintRecess(canvas,look,pocket.x-3,pocket.y-3,pocket.x+pocket.w+3,pocket.y+pocket.h+3,
                    float(pocket.y),float(pocket.y+pocket.h),dp);
        const SDL_Rect key{pocket.x+inset,pocket.y+inset,pocket.w-2*inset,pocket.h-2*inset};
        const float kr=std::min(key.w,key.h)*0.5f;
        paintBlackKey(canvas,key,held,[&](float x,float y) {return deviceRoundedDistance(key,kr,x,y);});
        const float kcx=key.x+key.w*0.5f,kcy=key.y+key.h*0.5f+(held ? 0.8f : 0);
        const Rgb ink=held ? Rgb{112,116,122} : Rgb{204,208,214};
        const float reach=11*k;
        canvas.paint(kcx-reach,kcy-reach,kcx+reach,kcy+reach,[&](float x,float y) {
            return canvas.edge(iconDistance(button.icon,(x-kcx)/k,(y-kcy)/k)*k-0.6f*k);
        },[&](float,float,Rgb) {return ink;});
    }
}

// The face under the silkscreen window: lit from above, darker to the bottom and the sides, then
// the window's lower edge and the bright chamfer of the face.
void paintRecessFace(Canvas& canvas, const RecessFaceLook& look, int width, float H) {
    canvas.paint(0,0,width,H,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        Rgb c=mix(look.face*1.08f,look.face*0.7f,std::pow(y/H,1.2f));
        c=c+Rgb{1,1,1.05f}*look.sheen*std::exp(-std::pow((y-10)/6,2.f));
        c=c+Rgb{1,1,1.1f}*look.flake*speckle(x,y);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.2f*t*t);
    });
    canvas.paint(0,0,width,3,[&](float,float y) {return canvas.edge(y-1.2f);},[&](float,float,Rgb) {return look.bezel;});
    canvas.paint(0,0,width,8,[&](float,float y) {return canvas.edge(std::fabs(y-3.4f)-1.8f)*0.85f;},
                 [&](float,float,Rgb) {return look.chamfer;});
    canvas.paint(0,0,width,8,[&](float,float y) {return canvas.edge(std::fabs(y-2.1f)-0.5f)*0.85f;},
                 [&](float,float,Rgb) {return look.chamferHighlight;});
    canvas.paint(0,4,width,9,[&](float,float y) {return canvas.edge(std::fabs(y-5.9f)-0.5f)*0.3f;},
                 [&](float,float,Rgb) {return look.chamferShadow;});
    canvas.paint(0,H-3,width,H,[&](float,float y) {return canvas.edge(std::fabs(y-H+0.8f)-0.8f)*0.5f;},
                 [&](float,float,Rgb) {return look.foot;});
    if(look.edgeWidth<=0)return;
    // The body round the face: the face's rounded outline, then the body colour outside it, lit
    // along the face's rim.
    const float e=look.edgeWidth;
    const SDL_Rect face{int(e),-40,int(width-2*e),int(H+40-e)};
    auto d=[&](float x,float y) {return deviceRoundedDistance(face,18,x,y);};
    canvas.paint(0,0,width,H,[&](float x,float y) {return canvas.edge(-d(x,y));},[&](float x,float y,Rgb) {
        return mix(look.edge*1.15f,look.edge*0.7f,clamp01(d(x,y)/e))+Rgb{3,3,4}*speckle(x,y);
    });
    canvas.paint(0,0,width,H,[&](float x,float y) {return canvas.edge(std::fabs(d(x,y)-0.5f)-0.5f)*0.7f;},
                 [&](float,float,Rgb) {return look.chamferHighlight;});
}

void paintM125Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                       const RecessFaceLook& look) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    paintRecessFace(canvas,look,width,H);

    paintRecessedAppKeys(canvas,profile,ox,pressed,look);

    // Scroll keys: two black keys, round at their outer ends and squarer where they meet, each
    // with a dimple, in one peanut-shaped well.
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        if(profile.buttons[i].key==keyIdUp)up=&profile.buttons[i];
        if(profile.buttons[i].key==keyIdDown)dn=&profile.buttons[i];
    }
    if(!up || !dn)return;
    const SDL_Rect a=shifted(up->bounds),b=shifted(dn->bounds);
    const float cx=a.x+a.w*0.5f,lobe=a.w*0.5f,top=a.y+lobe,bottom=b.y+b.h-lobe;
    auto dw=[&](float x,float y) {return m125Peanut(x,y,cx,top,bottom,lobe+6,lobe);};
    const float wy0=a.y-6,wy1=b.y+b.h+6;
    paintRecess(canvas,look,cx-lobe-11,wy0-3,cx+lobe+11,wy1+3,wy0,wy1,dw);
    for(const auto* button:{up,dn}) {
        const SDL_Rect key=shifted(button->bounds);
        const bool held=down(button->key),isUp=button==up;
        // Round outer end, small corners at the inner end.
        const float outer=key.w*0.5f-0.5f,inner=5;
        auto dk=[&](float x,float y) {
            const bool upperHalf=y<key.y+key.h*0.5f;
            return deviceRoundedDistance(key,upperHalf==isUp ? outer : inner,x,y);
        };
        paintBlackKey(canvas,key,held,dk);
        if(look.plainScroll)continue;
        // A small dimple, shaded the other way from the key: dark at the top, lit at the bottom.
        const float sink=held ? 0.8f : 0,dcx=key.x+key.w*0.5f,dcy=key.y+key.h*0.5f+(isUp ? -1.5f : 1.5f)+sink;
        canvas.paint(dcx-6,dcy-6,dcx+6,dcy+6,[&](float x,float y) {return canvas.edge(std::hypot(x-dcx,y-dcy)-3.6f);},
                     [&](float,float y,Rgb) {
            const Rgb c=mix(Rgb{12,13,15},Rgb{46,48,53},clamp01((y-dcy+3.6f)/7.2f));
            return held ? c*0.7f : c;
        });
        canvas.paint(dcx-6,dcy-6,dcx+6,dcy+6,[&](float x,float y) {
            return canvas.edge(std::fabs(std::hypot(x-dcx,y-dcy)-3.4f)-0.35f)*(held?0.1f:0.4f)*clamp01((y-dcy)/3.6f);
        },[](float,float,Rgb) {return Rgb{110,114,122};});
    }
}

// The Palm V rocker: a tall rounded key pinched in at its waist, d negative inside.
float vRocker(float x, float y, const SDL_Rect& r, float corner, float pinch) {
    const float cy=r.y+r.h*0.5f;
    return deviceRoundedDistance(r,corner,x,y)+pinch*std::exp(-std::pow((y-cy)/(r.h*0.2f),2.f));
}

void paintVControls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                    const RecessFaceLook& vLook) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    paintRecessFace(canvas,vLook,width,H);
    // Small oval keys in thin collars.
    paintRecessedAppKeys(canvas,profile,ox,pressed,vLook,3,1.0f);

    // Rocker: one narrow black pill in a matching recess, a little waisted, its upper half rocking
    // up and its lower half down, with a fine seam across the waist.
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        if(profile.buttons[i].key==keyIdUp)up=&profile.buttons[i];
        if(profile.buttons[i].key==keyIdDown)dn=&profile.buttons[i];
    }
    if(!up || !dn)return;
    const SDL_Rect shape=shifted(up->shape),b=shifted(dn->bounds);
    const float corner=deviceButtonCorner(profile,*up),split=float(b.y);
    auto well=[&](float x,float y) {return vRocker(x,y,shape,corner,1.2f)-0.5f;};
    paintRecess(canvas,vLook,shape.x-4,shape.y-4,shape.x+shape.w+4,shape.y+shape.h+4,
                float(shape.y),float(shape.y+shape.h),well);
    const SDL_Rect key{shape.x+3,shape.y+3,shape.w-6,shape.h-6};
    for(int half=0;half<2;++half) {
        const SDL_Rect r=half ? SDL_Rect{key.x,int(split),key.w,key.y+key.h-int(split)} : SDL_Rect{key.x,key.y,key.w,int(split)-key.y};
        const bool held=down(half ? keyIdDown : keyIdUp);
        paintBlackKey(canvas,r,held,[&](float x,float y) {
            const float d=vRocker(x,y,key,corner-3,1.2f);
            return std::max(d,half ? split+0.4f-y : y-split+0.4f);
        });
    }
}

void paintIIIcControls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    // Blue-black textured plastic, lit from above.
    const Rgb body{44,47,57};
    canvas.paint(0,0,width,H,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        Rgb c=mix(body*1.1f,body*0.75f,std::pow(y/H,1.2f));
        c=c+Rgb{6,6,7}*speckle(x,y);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.16f*t*t);
    });
    canvas.paint(0,0,width,3,[&](float,float y) {return canvas.edge(y-1.2f);},[](float,float,Rgb) {return Rgb{14,15,19};});
    canvas.paint(0,0,width,9,[&](float,float y) {return canvas.edge(std::fabs(y-3.6f)-1.2f)*0.5f;},
                 [](float,float,Rgb) {return Rgb{92,97,110};});

    // Dark oval keys, each in a matte dark grey collar.
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;const DeviceButton* power=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(button.key==keyIdUp)up=&button;
        if(button.key==keyIdDown)dn=&button;
        if(button.key==keyIdPower)power=&button;
        if(button.key==keyIdUp || button.key==keyIdDown || button.key==keyIdPower)continue;
        const bool held=down(button.key);
        const SDL_Rect pocket=shifted(button.bounds);
        const float pr=deviceButtonCorner(profile,button);
        auto dp=[&](float x,float y) {return deviceRoundedDistance(pocket,pr,x,y);};
        const float x0=pocket.x-3,y0=pocket.y-3,x1=pocket.x+pocket.w+3,y1=pocket.y+pocket.h+4;
        // The collar, a little lighter along the bottom, with a faint lit lip.
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dp(x,y));},[&](float x,float y,Rgb) {
            return mix(Rgb{50,53,62},Rgb{66,70,80},clamp01((y-pocket.y)/pocket.h))+Rgb{4,4,5}*speckle(x,y);
        });
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
            return canvas.edge(std::fabs(dp(x,y)+0.6f)-0.4f)*0.5f*clamp01((y-pocket.y)/pocket.h-0.3f);
        },[](float,float,Rgb) {return Rgb{96,101,114};});
        const SDL_Rect key{pocket.x+5,pocket.y+5,pocket.w-10,pocket.h-10};
        const float kr=std::min(key.w,key.h)*0.5f;
        paintBlackKey(canvas,key,held,[&](float x,float y) {return deviceRoundedDistance(key,kr,x,y);});
        const float kcx=key.x+key.w*0.5f,kcy=key.y+key.h*0.5f+(held ? 0.8f : 0);
        const Rgb ink=held ? Rgb{108,114,124} : Rgb{198,204,214};
        const float k=1.3f,reach=11*k;
        canvas.paint(kcx-reach,kcy-reach,kcx+reach,kcy+reach,[&](float x,float y) {
            return canvas.edge(iconDistance(button.icon,(x-kcx)/k,(y-kcy)/k)*k-0.6f*k);
        },[&](float,float,Rgb) {return ink;});
    }

    // Scroll keys: two small separate oval pebbles, one over the other, each in a thin collar.
    if(up && dn) {
        for(const auto* button:{up,dn}) {
            const SDL_Rect key=shifted(button->bounds);
            const float kr=deviceButtonCorner(profile,*button);
            auto dk=[&](float x,float y) {return deviceRoundedDistance(key,kr,x,y);};
            canvas.paint(key.x-4,key.y-4,key.x+key.w+4,key.y+key.h+4,[&](float x,float y) {return canvas.edge(dk(x,y)-2.2f);},
                         [&](float x,float y,Rgb) {return Rgb{54,57,66}+Rgb{4,4,5}*speckle(x,y);});
            paintBlackKey(canvas,key,down(button->key),dk);
        }
    }
    if(power)paintTealPower(canvas,profile,power,ox,pressed);
}

// Glyphs on the silkscreen discs, filled: signed distance in LCD pixels from the disc centre.
float silkscreenDiscGlyph(SilkscreenIcon icon, float x, float y) {
    switch(icon) {
        case SilkscreenIcon::home: {
            // A house seen from the front left: gable end, roof running back, side wall with a door.
            const std::array<std::array<float,2>,5> gable{{{-12,1},{-5,-7},{2,1},{2,11},{-12,11}}};
            const std::array<std::array<float,2>,4> roof{{{-4,-9},{6,-12},{13,-4},{3,-1}}};
            const std::array<std::array<float,2>,4> side{{{4,1},{12,-2},{12,8},{4,11}}};
            float d=std::min({polygon(x,y,gable),polygon(x,y,roof),polygon(x,y,side),box(x,y,8,-14,10.5f,-8)});
            d=std::max(d,-(segment(x,y,-6,-7.6f,3.6f,-0.2f)-0.8f));
            d=std::max(d,-box(x,y,6.2f,3,9.4f,10));
            return std::max(d,-box(x,y,-8,3,-4,7));
        }
        case SilkscreenIcon::menu: {
            // A pull-down: a title bar with a small arrow over a list.
            const std::array<std::array<float,2>,3> arrow{{{-8.2f,-8.4f},{-4,-8.4f},{-6.1f,-6.2f}}};
            float d=std::max(box(x,y,-10,-10.5f,10,-4.5f),-polygon(x,y,arrow));
            float list=box(x,y,-7,-2.5f,7,10.5f);
            for(float row:{0.9f,4.3f,7.7f})list=std::max(list,-box(x,y,-8,row-0.6f,8,row+0.6f));
            return std::min(d,list);
        }
        case SilkscreenIcon::favorites: {
            std::array<std::array<float,2>,10> p;
            for(int i=0;i<10;++i) {
                const float a=degrees(-90+36*i),r=i%2 ? 5 : 11.5f;
                p[i]={r*std::cos(a),r*std::sin(a)+1};
            }
            return polygon(x,y,p);
        }
        case SilkscreenIcon::calc: {
            // Four rounded keys in a square, with plus, divide, times and equals cut out.
            float d=1e9f;
            for(float kx:{-5.4f,5.4f})for(float ky:{-5.4f,5.4f})d=std::min(d,box(x,y,kx-2.6f,ky-2.6f,kx+2.6f,ky+2.6f)-2);
            auto cut=[&](float v) {d=std::max(d,-(v-0.75f));};
            cut(std::min(segment(x,y,-8,-5.4f,-2.8f,-5.4f),segment(x,y,-5.4f,-8,-5.4f,-2.8f)));
            cut(std::min({segment(x,y,2.8f,-5.4f,8,-5.4f),std::hypot(x-5.4f,y+7.9f)-0.3f,std::hypot(x-5.4f,y+2.9f)-0.3f}));
            cut(std::min(segment(x,y,-7.4f,3.4f,-3.4f,7.4f),segment(x,y,-7.4f,7.4f,-3.4f,3.4f)));
            cut(std::min(segment(x,y,2.8f,4.1f,8,4.1f),segment(x,y,2.8f,6.7f,8,6.7f)));
            return d;
        }
        case SilkscreenIcon::find:
            return std::min(ring(x,y,2.5f,-2.5f,6.3f)-1.8f,segment(x,y,-2.6f,2.6f,-8.6f,8.6f)-2.3f);
        case SilkscreenIcon::hotSync: {
            // Two arrows chasing each other clockwise round a circle.
            float d=1e9f;
            for(float a0:{190.f,10.f}) {
                const float a1=degrees(a0+118),c=std::cos(a1),s=std::sin(a1);
                const std::array<std::array<float,2>,3> head{{{9*c-5.5f*s,9*s+5.5f*c},{14.5f*c,14.5f*s},{3.5f*c,3.5f*s}}};
                d=std::min({d,arc(x,y,0,0,9,degrees(a0),a1)-2.2f,polygon(x,y,head)});
            }
            return d;
        }
        default: return 1e9f;
    }
}

// Printed silkscreen colours and sizes; mark scales the clock and brightness glyphs and label the
// abc and 123 labels (mark when 0).
struct SilkscreenLook {
    Rgb panelTop, panelBottom, edge, ink, discTop, discBottom, glyph;
    float vignette, line, discInset, mark, label{0};
};

void paintT415Silkscreen(Canvas& canvas, const DeviceSilkscreen& silk);
void paintPilotSilkscreen(Canvas& canvas, const DeviceSilkscreen& silk);

// The Palm III's Home glyph, in silkscreenDiscGlyph's units: a thick arrow sweeping up from the
// lower left and pointing to the upper right.
float applicationsArrow(float x, float y) {
    const float cx=6,cy=6,r=14,end=degrees(248);
    const float px=cx+r*std::cos(end),py=cy+r*std::sin(end),tx=-std::sin(end),ty=std::cos(end),nx=std::cos(end),ny=std::sin(end);
    const std::array<std::array<float,2>,3> head{{{px+11*tx,py+11*ty},{px+8*nx,py+8*ny},{px-8*nx,py-8*ny}}};
    return std::min(arc(x,y,cx,cy,r,degrees(158),degrees(246))-3,polygon(x,y,head));
}

// The Palm III's printed names under Home, Menu, Calc and Find.
const char* palmIIILabel(SilkscreenIcon icon) {
    switch(icon) {
        case SilkscreenIcon::home: return "APPLICATIONS";
        case SilkscreenIcon::menu: return "MENU";
        case SilkscreenIcon::calc: return "CALCULATOR";
        case SilkscreenIcon::find: return "FIND";
        default: return "";
    }
}

// Capitals set round the foot of a circle, reading left to right, their tops gap units from it.
void paintArcLabel(Canvas& canvas, const char* text, float cx, float cy, float gap, float k, Rgb ink) {
    const int n=int(std::strlen(text));
    if(!n)return;
    const float base=gap+7*k,step=6.2f*k/(gap+3.5f*k);
    auto at=[&](int i) {return degrees(90)+((n-1)*0.5f-i)*step;};
    canvas.paint(cx-base-4,cy-base-4,cx+base+4,cy+base+4,[&](float x,float y) {
        const float a=std::atan2(y-cy,x-cx);
        const int closest=int(std::lround((degrees(90)-a)/step+(n-1)*0.5f));
        float d=1e9f;
        for(int i=std::max(0,closest-1);i<=std::min(n-1,closest+1);++i) {
            const float t=at(i),bx=cx+base*std::cos(t),by=cy+base*std::sin(t);
            const float u=(x-bx)*std::sin(t)-(y-by)*std::cos(t),v=(x-bx)*std::cos(t)+(y-by)*std::sin(t);
            d=std::min(d,glyphDistance(text[i],u/k,v/k)*k);
        }
        return canvas.edge(d-0.5f);
    },[&](float,float,Rgb) {return ink;});
}

void paintSilkscreen(Canvas& canvas, const DeviceSilkscreen& silk) {
    if(silk.style==SilkscreenStyle::t415)return paintT415Silkscreen(canvas,silk);
    if(silk.style==SilkscreenStyle::pilot || silk.style==SilkscreenStyle::pilotEarly)return paintPilotSilkscreen(canvas,silk);
    const float W=silk.width,H=silk.height;
    // E2: dark grey print with light grey discs. Zire 72: a bluer grey with silver discs.
    // m515: light grey-green print with pale discs and one Graffiti box. IIIx: pale speckled
    // sage with dark discs and a narrower box. m125: pale grey-green with black discs, the m515's
    // box and corner glyphs, its labels set at a slant. V: greener, with the IIIx's box and the
    // m125's slanted labels. m500: the m515's layout printed light with dark discs. Every label is
    // small and set at a slant, abc falling to the right and 123 rising.
    const bool iiix=silk.style==SilkscreenStyle::iiix,m125=silk.style==SilkscreenStyle::m125;
    // IIIc: printed light on a dark panel, with the IIIx's box and smaller discs.
    const bool v=silk.style==SilkscreenStyle::v,iiic=silk.style==SilkscreenStyle::iiic;
    const bool m500=silk.style==SilkscreenStyle::m500,m515=silk.style==SilkscreenStyle::m515 || m500;
    // Palm III: the IIIx's layout on a mint panel, with smaller discs each labelled round its foot.
    const bool palmIII=silk.style==SilkscreenStyle::iii;
    const bool palmZ22=silk.style==SilkscreenStyle::palmZ22;
    const bool narrow=iiix || v || iiic || palmIII,slanted=m125 || v || iiix || iiic || m515 || palmIII;
    const bool iiixLabels=iiix || iiic || palmIII;
    const SilkscreenLook look=
        palmIII ? SilkscreenLook{Rgb{158,206,190},Rgb{146,194,178},Rgb{58,72,66},Rgb{30,44,40},
                                 Rgb{44,58,54},Rgb{22,32,30},Rgb{178,216,202},0.07f,0.8f,6,1.25f,0.85f} :
        iiic ? SilkscreenLook{Rgb{62,65,74},Rgb{54,57,66},Rgb{24,26,30},Rgb{196,200,208},
                              Rgb{214,218,224},Rgb{188,192,200},Rgb{44,47,56},0.07f,0.8f,12,1.25f,0.85f} :
        m500 ? SilkscreenLook{Rgb{184,192,182},Rgb{172,180,170},Rgb{70,74,68},Rgb{34,37,34},
                              Rgb{58,61,60},Rgb{30,32,32},Rgb{196,202,192},0.06f,1,2,1.4f,1} :
        v ? SilkscreenLook{Rgb{182,192,166},Rgb{170,180,154},Rgb{56,60,54},Rgb{26,28,25},
                           Rgb{42,45,41},Rgb{20,22,20},Rgb{188,198,176},0.06f,1,6,1.3f} :
        m125 ? SilkscreenLook{Rgb{178,186,178},Rgb{166,174,166},Rgb{56,60,57},Rgb{24,26,25},
                              Rgb{46,49,48},Rgb{20,22,21},Rgb{186,194,186},0.06f,1,2,1.4f} :
        iiix ? SilkscreenLook{Rgb{178,188,164},Rgb{166,176,152},Rgb{60,64,58},Rgb{34,37,34},
                              Rgb{58,62,60},Rgb{34,37,36},Rgb{188,198,176},0.07f,0.8f,6,1.25f,0.85f} :
        palmZ22 ? SilkscreenLook{Rgb{22,22,26},Rgb{17,17,20},Rgb{7,7,9},Rgb{192,194,196},
                                 {},{},Rgb{218,220,222},0.04f,0.7f,4,1.45f,1.15f} :
        // Zire 31: a black panel printed light grey, with light grey discs and dark glyphs.
        silk.style==SilkscreenStyle::zire31 ? SilkscreenLook{Rgb{34,35,40},Rgb{22,23,27},Rgb{8,8,10},Rgb{176,180,188},
                                                             Rgb{204,207,212},Rgb{168,172,180},Rgb{30,32,38},0.06f,1,4,1.6f,1.3f} :
        silk.style==SilkscreenStyle::zire72 ? SilkscreenLook{Rgb{82,87,100},Rgb{74,79,92},Rgb{36,39,46},Rgb{178,183,194},
                                                             Rgb{196,200,208},Rgb{170,175,184},Rgb{50,54,64},0.08f,0.5f,4,1}
      : m515 ? SilkscreenLook{Rgb{132,139,128},Rgb{122,129,118},Rgb{70,74,68},Rgb{236,240,232},
                              Rgb{228,231,224},Rgb{204,208,200},Rgb{70,75,68},0.06f,1,2,1.4f,1}
      : SilkscreenLook{Rgb{68,72,76},Rgb{62,66,70},Rgb{38,40,43},Rgb{158,162,165},
                       Rgb{172,175,177},Rgb{156,159,161},Rgb{72,76,80},0.06f,0.45f,4,1};
    const bool oneBox=m515 || narrow || m125;
    const Rgb ink=look.ink;
    // Printed panel over the digitizer.
    canvas.paint(0,0,W,H,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        Rgb c=mix(look.panelTop,look.panelBottom,y/H);
        if(iiix || iiic || slanted)c=c+Rgb{12,12,12}*(iiix || palmIII ? 1 : 0.5f)*speckle(x,y);
        const float t=std::fabs(x-W*0.5f)/(W*0.5f);
        return c*(1-look.vignette*t*t);
    });
    canvas.paint(0,0,W,1.5f*silk.unit,[&](float,float y) {return canvas.edge(y-0.6f*silk.unit);},[&](float,float,Rgb) {return look.edge;});
    // Graffiti box, the printed bounds of the letter and number areas.
    // Box lines on odd units sit on LCD pixel centres at 2 units per pixel.
    const float inset=narrow ? -7 : 5;
    const float bx0=silk.letters.x-inset,bx1=silk.numbers.x+silk.numbers.w+inset,by0=3,by1=H-3,bc=narrow ? 6 : 9;
    if(oneBox) {
        // One rounded box with triangles at the top and bottom marking the split.
        const SDL_Rect frame{int(bx0),int(by0),int(bx1-bx0),int(by1-by0)};
        const float split=silk.numbers.x;
        const std::array<std::array<float,2>,3> top{{{split-4.5f,by0},{split+4.5f,by0},{split,by0+6}}};
        const std::array<std::array<float,2>,3> bottom{{{split-4.5f,by1},{split+4.5f,by1},{split,by1-6}}};
        canvas.paint(0,0,W,H,[&](float x,float y) {
            return canvas.edge(std::min({std::fabs(deviceRoundedDistance(frame,bc,x,y))-look.line,
                                         polygon(x,y,top),polygon(x,y,bottom)}));
        },[&](float,float,Rgb) {return ink;});
    } else {
        // Thin lines between the button columns and the Graffiti areas, and ticks splitting
        // letters from numbers at the top and bottom.
        auto lines=[&](float x,float y) {
            // Lines sit on LCD pixel centres so they stay sharp at normal size.
            const float split=silk.numbers.x+0.5f;
            const float tick=std::min(box(x,y,split-look.line,0,split+look.line,13),box(x,y,split-look.line,H-15,split+look.line,H));
            const float left=silk.letters.x-(palmZ22 ? 0.5f : 5.5f);
            const float right=silk.numbers.x+silk.numbers.w+(palmZ22 ? 0.5f : 7.5f);
            return std::min({tick,std::fabs(x-left)-look.line,std::fabs(x-right)-look.line});
        };
        canvas.paint(0,0,W,H,[&](float x,float y) {return canvas.edge(lines(x,y));},[&](float,float,Rgb) {return ink;});
    }
    const float k=look.mark;
    for(size_t i=0;i<silk.count;++i) {
        const auto& button=silk.buttons[i];
        SDL_Rect r=button.bounds;
        r.h=std::min(r.y+r.h,silk.height)-r.y;
        const float cx=r.x+r.w*0.5f;
        switch(button.icon) {
            case SilkscreenIcon::clock:
            case SilkscreenIcon::brightness:
            case SilkscreenIcon::contrast: {
                // Small glyph near the top of its rectangle; inside the box's corners on the m515.
                const float gx=oneBox ? (button.icon==SilkscreenIcon::clock ? bx0+9 : bx1-9) : cx;
                const float cy=oneBox ? by0+9 : r.y+7;
                canvas.paint(gx-8*k,cy-8*k,gx+8*k,cy+8*k,[&](float x,float y) {
                    x=(x-gx)/k;y=(y-cy)/k;
                    float d;
                    if(button.icon==SilkscreenIcon::clock) {
                        d=std::min({ring(x,y,0,0,4.4f),segment(x,y,0,0,0,-2.8f),segment(x,y,0,0,2,0.9f)});
                    } else if(button.icon==SilkscreenIcon::contrast) {
                        // A circle, its right half filled.
                        d=ring(x,y,0,0,4.4f);
                        if(x>0)d=std::min(d,std::hypot(x,y)-4.4f);
                        d=std::min(d,std::max(std::fabs(x)-0.2f,std::hypot(x,y)-4.4f));
                    } else {
                        d=ring(x,y,0,0,2.1f);
                        for(int n=0;n<8;++n)d=std::min(d,std::hypot(x-4.6f*std::cos(degrees(45*n)),y-4.6f*std::sin(degrees(45*n)))-0.3f);
                    }
                    return canvas.edge(d*k-0.5f*k);
                },[&](float,float,Rgb) {return ink;});
                break;
            }
            case SilkscreenIcon::letters:
            case SilkscreenIcon::numbers: {
                const bool letters=button.icon==SilkscreenIcon::letters;
                const char* text=letters ? (oneBox ? "abc" : "ABC") : "123";
                // Set in the box's lower corners, each with a dot; the IIIx's a little smaller,
                // with the dot below the first character.
                const float lk=look.label>0 ? look.label : k;
                const float tx=oneBox ? (letters ? bx0+(iiixLabels ? 15 : m515 ? 16 : 19) : bx1-(iiixLabels ? 15 : m515 ? 16 : 19)) : cx;
                const float base=oneBox ? by1-(iiixLabels ? 7 : slanted ? 9 : 6) : r.y+r.h-6;
                const float slant=slanted ? degrees(letters ? 24 : -24) : 0,cs=std::cos(slant),sn=std::sin(slant);
                canvas.paint(tx-14*lk,base-12*lk,tx+14*lk,base+6*lk,[&](float x,float y) {
                    const float u=(x-tx)*cs+(y-base)*sn,v=-(x-tx)*sn+(y-base)*cs;
                    return canvas.edge(textDistance(text,u/lk,v/lk)*lk-0.75f*lk);
                },[&](float,float,Rgb) {return ink;});
                if(oneBox) {
                    const float dx=letters ? bx0+(iiixLabels ? 7 : 6) : bx1-(iiixLabels ? 7 : 6),dy=by1-(iiixLabels ? 4.5f : slanted ? 5 : 6);
                    canvas.paint(dx-3,dy-3,dx+3,dy+3,[&](float x,float y) {return canvas.edge(std::hypot(x-dx,y-dy)-1.8f);},
                                 [&](float,float,Rgb) {return ink;});
                }
                break;
            }
            default: {
                // Lighter disc with a dark glyph, centred on the reachable rectangle; on the Palm III
                // a smaller one set a little high, its label round its foot.
                const float cy=r.y+r.h*0.5f-(palmIII ? 2.5f : 0),R=palmIII ? 17 : std::min(r.w,r.h)*0.5f-look.discInset;
                if(!palmZ22) {
                    canvas.paint(cx-R-1,cy-R-1,cx+R+1,cy+R+1,[&](float x,float y) {
                        return canvas.edge(std::hypot(x-cx,y-cy)-R);
                    },[&](float x,float y,Rgb) {
                        return mix(look.discTop,look.discBottom,clamp01((y-cy+R)/(2*R)))*(1-0.04f*clamp01((x-cx)/R));
                    });
                }
                const bool arrow=palmIII && button.icon==SilkscreenIcon::home;
                canvas.paint(cx-R,cy-R,cx+R,cy+R,[&](float x,float y) {
                    x=(x-cx)*19/R;y=(y-cy)*19/R;
                    return canvas.edge((arrow ? applicationsArrow(x,y) : silkscreenDiscGlyph(button.icon,x,y))*R/19);
                },[&](float,float,Rgb) {return look.glyph;});
                if(palmIII)paintArcLabel(canvas,palmIIILabel(button.icon),cx,cy,R+1.6f,0.62f,ink);
            }
        }
    }
}

// T415 silkscreen, one unit per LCD pixel: a black panel with Home, Menu, Calc and Find as pale
// tiles with the glyphs in dark lines, a thin light Graffiti box with the split marked top and
// bottom, a small light a and 1 in the box's lower corners and the contrast mark in the bottom
// left corner.
void paintT415Silkscreen(Canvas& canvas, const DeviceSilkscreen& silk) {
    const float W=silk.width,H=silk.height;
    const Rgb panelTop{26,27,30},panelBottom{16,17,19},ink{34,40,46},print{196,200,204},tileTop{170,180,186},tileBottom{156,166,172};
    canvas.paint(0,0,W,H,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float t=std::fabs(x-W*0.5f)/(W*0.5f);
        return mix(panelTop,panelBottom,y/H)*(1-0.05f*t*t);
    });
    // The LCD bezel's lower edge: a dark line, then a faint lip.
    canvas.paint(0,0,W,1.5f,[&](float,float y) {return canvas.edge(y-0.6f);},[](float,float,Rgb) {return Rgb{6,6,7};});
    canvas.paint(0,1,W,3.5f,[&](float,float y) {return canvas.edge(std::fabs(y-2.2f)-0.5f)*0.8f;},[](float,float,Rgb) {return Rgb{86,88,94};});
    // The Graffiti box round both areas, with small triangles at the split.
    const float bx0=silk.letters.x,bx1=silk.numbers.x+silk.numbers.w,by0=silk.letters.y-2,by1=H-4;
    const SDL_Rect frame{int(bx0),int(by0),int(bx1-bx0),int(by1-by0)};
    const float split=silk.numbers.x;
    const std::array<std::array<float,2>,3> top{{{split-4,by0},{split+4,by0},{split,by0+5}}};
    const std::array<std::array<float,2>,3> bottom{{{split-4,by1},{split+4,by1},{split,by1-5}}};
    canvas.paint(0,0,W,H,[&](float x,float y) {
        return canvas.edge(std::min({std::fabs(deviceRoundedDistance(frame,5,x,y))-0.6f,polygon(x,y,top),polygon(x,y,bottom)}));
    },[&](float,float,Rgb) {return print;});
    for(size_t i=0;i<silk.count;++i) {
        const auto& button=silk.buttons[i];
        SDL_Rect r=button.bounds;
        r.h=std::min(r.y+r.h,silk.height)-r.y;
        const float cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f;
        switch(button.icon) {
            case SilkscreenIcon::letters:
            case SilkscreenIcon::numbers: {
                // Kept inside the box; the ROM's 123 area runs past its right edge.
                const bool letters=button.icon==SilkscreenIcon::letters;
                const char* text=letters ? "a" : "1";
                const float k=1.f,base=by1-3;
                const float cx=letters ? bx0+7 : bx1-7;
                canvas.paint(cx-14*k,base-10*k,cx+14*k,base+4*k,[&](float x,float y) {
                    return canvas.edge(textDistance(text,(x-cx)/k,(y-base)/k)*k-0.6f*k);
                },[&](float,float,Rgb) {return print;});
                break;
            }
            case SilkscreenIcon::contrast:
            case SilkscreenIcon::brightness: {
                // A small circle, its right half filled, on the panel's left edge or its spot's middle.
                const float gx=std::max(5.f,cx),gy=cy;
                canvas.paint(gx-5,gy-5,gx+5,gy+5,[&](float x,float y) {
                    x-=gx;y-=gy;
                    float d=std::fabs(std::hypot(x,y)-3.2f)-0.5f;
                    if(x>0)d=std::min(d,std::hypot(x,y)-3.2f);
                    return canvas.edge(d);
                },[&](float,float,Rgb) {return print;});
                break;
            }
            default: {
                // A pale tile with a dark glyph: Home and Find in outline,
                // Calc as four signs split by a cross.
                const float R=std::min(r.w,r.h)*0.5f-1.5f;
                const SDL_Rect tile{int(std::lround(cx-R)),int(std::lround(cy-R)),int(std::lround(2*R)),int(std::lround(2*R))};
                canvas.paint(cx-R-1,cy-R-1,cx+R+1,cy+R+1,[&](float x,float y) {
                    return canvas.edge(deviceRoundedDistance(tile,2.5f,x,y));
                },[&](float,float y,Rgb) {return mix(tileTop,tileBottom,clamp01((y-cy+R)/(2*R)));});
                const float g=R*1.05f;
                canvas.paint(cx-R,cy-R,cx+R,cy+R,[&](float x,float y) {
                    const float u=(x-cx)*19/g,v=(y-cy)*19/g;
                    float d;
                    if(button.icon==SilkscreenIcon::calc) {
                        const float a=7.5f;
                        d=std::min({std::max(std::fabs(u)-0.6f,std::fabs(v)-16.f),std::max(std::fabs(v)-0.6f,std::fabs(u)-16.f),
                                    segment(u,v,-a-4,-a,-a+4,-a)-1.4f,segment(u,v,-a,-a-4,-a,-a+4)-1.4f,
                                    segment(u,v,a-4,-a,a+4,-a)-1.4f,std::hypot(u-a,v+a-3.4f)-1.5f,std::hypot(u-a,v+a+3.4f)-1.5f,
                                    segment(u,v,-a-3,a-3,-a+3,a+3)-1.4f,segment(u,v,-a-3,a+3,-a+3,a-3)-1.4f,
                                    segment(u,v,a-4,a,a+4,a)-1.4f});
                    } else {
                        d=silkscreenDiscGlyph(button.icon,u,v);
                        if(button.icon!=SilkscreenIcon::menu)d=std::fabs(d)-1.2f;
                    }
                    return canvas.edge(d*g/19);
                },[&](float,float,Rgb) {return ink;});
            }
        }
    }
}

// Stroke font for the TG50 keyboard: a squared-off face with cut corners. Each glyph is
// polylines split by '|', points "x,y" on a cell 4 wide with capitals from y 0 to the baseline
// at 6; lowercase is 4 high and descenders reach 8.
const char* tg50GlyphStrokes(char c) {
    switch(c) {
        case 'A': return "0,6 0,1 1,0 3,0 4,1 4,6|0,3.5 4,3.5";
        case 'B': return "0,3 3,3 4,4 4,5 3,6 0,6 0,0 3,0 4,1 4,2 3,3";
        case 'C': return "4,0 1,0 0,1 0,5 1,6 4,6";
        case 'D': return "0,0 3,0 4,1 4,5 3,6 0,6 0,0";
        case 'E': return "4,0 0,0 0,6 4,6|0,3 3,3";
        case 'F': return "4,0 0,0 0,6|0,3 3,3";
        case 'G': return "4,1 3,0 1,0 0,1 0,5 1,6 3,6 4,5 4,3.4 2.2,3.4";
        case 'H': return "0,0 0,6|4,0 4,6|0,3 4,3";
        case 'I': return "0.8,0 3.2,0|2,0 2,6|0.8,6 3.2,6";
        case 'J': return "4,0 4,5 3,6 1,6 0,5";
        case 'K': return "0,0 0,6|0,3.6 4,0|1.5,2.3 4,6";
        case 'L': return "0,0 0,6 4,6";
        case 'M': return "0,6 0,0 2,3 4,0 4,6";
        case 'N': return "0,6 0,0 4,6 4,0";
        case 'O': case '0': return "1,0 3,0 4,1 4,5 3,6 1,6 0,5 0,1 1,0";
        case 'P': return "0,6 0,0 3,0 4,1 4,2.4 3,3.4 0,3.4";
        case 'Q': return "1,0 3,0 4,1 4,5 3,6 1,6 0,5 0,1 1,0|2.6,4.6 4.2,6.2";
        case 'R': return "0,6 0,0 3,0 4,1 4,2.4 3,3.4 0,3.4|2.2,3.4 4,6";
        case 'S': return "4,1 3,0 1,0 0,1 0,2 1,3 3,3 4,4 4,5 3,6 1,6 0,5";
        case 'T': return "0,0 4,0|2,0 2,6";
        case 'U': return "0,0 0,5 1,6 3,6 4,5 4,0";
        case 'V': return "0,0 2,6 4,0";
        case 'W': return "0,0 1,6 2,2.6 3,6 4,0";
        case 'X': return "0,0 4,6|4,0 0,6";
        case 'Y': return "0,0 2,3 4,0|2,3 2,6";
        case 'Z': return "0,0 4,0 0,6 4,6";
        case '1': return "1,1 2,0 2,6";
        case '2': return "0,1 1,0 3,0 4,1 4,2.2 0,6 4,6";
        case '3': return "0,0 4,0 2,2.6 3,2.6 4,3.6 4,5 3,6 1,6 0,5";
        case '4': return "3,6 3,0 0,4 4,4";
        case '5': return "4,0 0,0 0,2.6 3,2.6 4,3.6 4,5 3,6 0,6";
        case '6': return "3.4,0 1,0 0,1 0,5 1,6 3,6 4,5 4,3.6 3,2.6 0,2.6";
        case '7': return "0,0 4,0 1.4,6";
        case '8': return "1,3 0,2 0,1 1,0 3,0 4,1 4,2 3,3 1,3 0,4 0,5 1,6 3,6 4,5 4,4 3,3";
        case '9': return "4,3.4 1,3.4 0,2.4 0,1 1,0 3,0 4,1 4,5 3,6 0.6,6";
        case 'a': return "0.4,2 3,2 3.6,2.6 3.6,6 1,6 0.4,5.4 0.4,4.6 1,4 3.6,4";
        case 'b': return "0.4,0 0.4,6 3,6 3.6,5.4 3.6,2.6 3,2 0.4,2";
        case 'c': return "3.6,2 1,2 0.4,2.6 0.4,5.4 1,6 3.6,6";
        case 'e': return "0.4,4 3.6,4 3.6,2.6 3,2 1,2 0.4,2.6 0.4,5.4 1,6 3.6,6";
        case 'f': return "3.4,0 2.2,0 1.6,0.6 1.6,6|0.4,2 3,2";
        case 'g': return "3.6,6 1,6 0.4,5.4 0.4,2.6 1,2 3.6,2 3.6,7.4 3,8 0.6,8";
        case 'h': return "0.4,0 0.4,6|0.4,2 3,2 3.6,2.6 3.6,6";
        case 'i': return "2,2 2,6|2,0.4 2,0.6";
        case 'k': return "0.6,0 0.6,6|3.6,2 0.6,4.4|1.8,3.6 3.6,6";
        case 'l': return "1.6,0 1.6,5.4 2.2,6 2.8,6";
        case 'n': return "0.4,6 0.4,2 3,2 3.6,2.6 3.6,6";
        case 'o': return "1,2 3,2 3.6,2.6 3.6,5.4 3,6 1,6 0.4,5.4 0.4,2.6 1,2";
        case 'p': return "0.4,8 0.4,2 3,2 3.6,2.6 3.6,5.4 3,6 0.4,6";
        case 'r': return "0.4,6 0.4,2|0.4,3.2 1.6,2 3.4,2";
        case 's': return "3.6,2 1,2 0.4,2.6 0.4,3.4 1,4 3,4 3.6,4.6 3.6,5.4 3,6 0.4,6";
        case 't': return "1.6,0.4 1.6,5.4 2.2,6 3.2,6|0.4,2 3.2,2";
        case '#': return "1.4,0.6 1,5.4|3,0.6 2.6,5.4|0,2.2 4,2.2|0,3.8 4,3.8";
        case '<': return "4,0.6 0,3 4,5.4";
        case '>': return "0,0.6 4,3 0,5.4";
        case '(': return "3,-0.4 1.8,0.8 1.8,5.2 3,6.4";
        case ')': return "1,-0.4 2.2,0.8 2.2,5.2 1,6.4";
        case '\\': return "0,0 4,6";
        case '/': return "4,0 0,6";
        case '$': return "4,1.4 3,0.6 1,0.6 0,1.6 0,2.4 1,3 3,3 4,3.6 4,4.4 3,5.4 1,5.4 0,4.6|2,-0.4 2,6.4";
        case '\'': return "2,0 2,2";
        case '~': return "0,3.4 1,2.4 3,3.6 4,2.6";
        case '%': return "4,0 0,6|0.4,0.4 1.6,0.4 1.6,1.6 0.4,1.6 0.4,0.4|2.4,4.4 3.6,4.4 3.6,5.6 2.4,5.6 2.4,4.4";
        case '+': return "2,1 2,5|0,3 4,3";
        case '*': return "2,0.8 2,5.2|0.2,1.9 3.8,4.1|0.2,4.1 3.8,1.9";
        case '=': return "0,2 4,2|0,4 4,4";
        case '@': return "3,4.2 3,2 1.6,2 1,2.6 1,3.6 1.6,4.2 4,4.2 4,1 3,0 1,0 0,1 0,5 1,6 3.6,6";
        case '_': return "0,6.4 4,6.4";
        case '-': return "0.6,3.2 3.4,3.2";
        case ';': return "2,2 2,2.2|2.2,4.8 1.4,6.8";
        case ',': return "2.2,5 1.4,7";
        case ':': return "2,2 2,2.2|2,5.6 2,5.8";
        case '.': return "2,5.6 2,5.8";
        // Used by the Dana legends.
        case 'd': return "3.6,0 3.6,6 1,6 0.4,5.4 0.4,2.6 1,2 3.6,2";
        case 'j': return "2.6,2 2.6,7.4 2,8 0.6,8|2.6,0.4 2.6,0.6";
        case 'm': return "0,6 0,2 1.6,2 2,2.4 2,6|2,2.4 2.4,2 3.6,2 4,2.4 4,6";
        case 'q': return "3.6,8 3.6,2 1,2 0.4,2.6 0.4,5.4 1,6 3.6,6";
        case 'u': return "0.4,2 0.4,5.4 1,6 3.6,6 3.6,2";
        case 'v': return "0.4,2 2,6 3.6,2";
        case 'w': return "0,2 1,6 2,3.4 3,6 4,2";
        case 'x': return "0.4,2 3.6,6|3.6,2 0.4,6";
        case 'y': return "0.4,2 0.4,5.4 1,6 3.6,6|3.6,2 3.6,7.4 3,8 0.6,8";
        case 'z': return "0.4,2 3.6,2 0.4,6 3.6,6";
        case '`': return "1.4,0 2.4,1.4";
        case '!': return "2,0 2,4|2,5.6 2,5.8";
        case '^': return "0.6,2 2,0 3.4,2";
        case '&': return "4,6 1,2 1,0.8 1.8,0 2.6,0 3.2,0.8 3.2,1.6 0,4 0,5.2 0.8,6 2.4,6 4,3.6";
        case '{': return "3,-0.4 2.2,0 2,0.6 2,2.4 1.2,3 2,3.6 2,5.4 2.2,6 3,6.4";
        case '}': return "1,-0.4 1.8,0 2,0.6 2,2.4 2.8,3 2,3.6 2,5.4 1.8,6 1,6.4";
        case '[': return "3,-0.4 1.8,-0.4 1.8,6.4 3,6.4";
        case ']': return "1,-0.4 2.2,-0.4 2.2,6.4 1,6.4";
        case '|': return "2,-0.4 2,6.4";
        case '"': return "1.4,0 1.4,2|2.6,0 2.6,2";
        case '?': return "0,1 1,0 3,0 4,1 4,2 2,3.4 2,4.2|2,5.6 2,5.8";
        default: return nullptr;
    }
}

struct Tg50Glyph {
    std::vector<std::array<float,4>> segments;
    float left, advance;
};
const Tg50Glyph& tg50Glyph(char c) {
    // Parsed once; C++ makes the static's set-up thread-safe.
    static const auto glyphs=[] {
        std::array<Tg50Glyph,128> g{};
        for(int i=0;i<128;++i) {
            g[i].left=0;g[i].advance=3;
            const char* p=tg50GlyphStrokes(char(i));
            if(!p)continue;
            float minX=1e9f,maxX=-1e9f,px=0,py=0;bool first=true;
            while(*p) {
                char* end;
                const float x=std::strtof(p,&end);p=end+1;
                const float y=std::strtof(p,&end);p=end;
                if(!first)g[i].segments.push_back({px,py,x,y});
                minX=std::min(minX,x);maxX=std::max(maxX,x);
                px=x;py=y;first=false;
                if(*p=='|')first=true;
                if(*p)++p;
            }
            g[i].left=minX;g[i].advance=maxX-minX+1.8f;
        }
        return g;
    }();
    return glyphs[size_t(c)&127];
}
// Distance from (x,y) to a line of text, both in cells of the font scaled by size, centred
// across x with the cap height from y 0 to 6.
float tg50TextDistance(const char* text, float x, float y, float size) {
    float total=0;
    for(const char* c=text;*c;++c)total+=tg50Glyph(*c).advance;
    float pen=-(total-1.8f)*0.5f*size,d=1e9f;
    for(const char* c=text;*c;++c) {
        const auto& g=tg50Glyph(*c);
        const float gx=(x-pen)/size+g.left;
        for(const auto& s:g.segments)d=std::min(d,segment(gx,y/size,s[0],s[1],s[2],s[3]));
        pen+=g.advance*size;
    }
    return d*size;
}
float tg50TextWidth(const char* text, float size) {
    float total=0;
    for(const char* c=text;*c;++c)total+=tg50Glyph(*c).advance;
    return (total-1.8f)*size;
}

// Pilot silkscreen, 2 units per LCD pixel: pale speckled grey-green print with dark discs and
// light glyphs, each disc's name arcing over it, one Graffiti box split by triangles and small
// slanted abc and 123 labels with dots in its lower corners.
void paintPilotSilkscreen(Canvas& canvas, const DeviceSilkscreen& silk) {
    const float W=silk.width,H=silk.height;
    const bool early=silk.style==SilkscreenStyle::pilotEarly;
    const Rgb panelTop=early ? Rgb{202,208,202} : Rgb{176,186,166};
    const Rgb panelBottom=early ? Rgb{185,192,187} : Rgb{164,174,154};
    const Rgb ink=early ? Rgb{70,74,70} : Rgb{40,44,40};
    const Rgb discTop=early ? Rgb{92,97,94} : Rgb{62,66,64};
    const Rgb discBottom=early ? Rgb{66,71,68} : Rgb{34,37,36};
    const Rgb glyph=early ? Rgb{220,225,217} : Rgb{190,198,180};
    canvas.paint(0,0,W,H,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float t=std::fabs(x-W*0.5f)/(W*0.5f);
        return (mix(panelTop,panelBottom,y/H)+Rgb{10,10,10}*speckle(x,y))*(1-0.07f*t*t);
    });
    canvas.paint(0,0,W,3,[&](float,float y) {return canvas.edge(y-1.2f);},[](float,float,Rgb) {return Rgb{60,64,58};});
    const float bx0=silk.letters.x+7,bx1=silk.numbers.x+silk.numbers.w-7,by0=3,by1=H-3;
    const SDL_Rect frame{int(bx0),int(by0),int(bx1-bx0),int(by1-by0)};
    const float split=silk.numbers.x;
    const std::array<std::array<float,2>,3> top{{{split-4.5f,by0},{split+4.5f,by0},{split,by0+6}}};
    const std::array<std::array<float,2>,3> bottom{{{split-4.5f,by1},{split+4.5f,by1},{split,by1-6}}};
    canvas.paint(0,0,W,H,[&](float x,float y) {
        return canvas.edge(std::min({std::fabs(deviceRoundedDistance(frame,6,x,y))-0.8f,polygon(x,y,top),polygon(x,y,bottom)}));
    },[&](float,float,Rgb) {return ink;});
    for(size_t i=0;i<silk.count;++i) {
        const auto& button=silk.buttons[i];
        const SDL_Rect& r=button.bounds;
        const float cx=r.x+r.w*0.5f;
        if(button.icon==SilkscreenIcon::letters || button.icon==SilkscreenIcon::numbers) {
            const bool letters=button.icon==SilkscreenIcon::letters;
            const float k=0.85f,tx=letters ? bx0+15 : bx1-15,base=by1-7;
            const float slant=degrees(letters ? 24 : -24),cs=std::cos(slant),sn=std::sin(slant);
            canvas.paint(tx-14*k,base-12*k,tx+14*k,base+6*k,[&](float x,float y) {
                const float u=(x-tx)*cs+(y-base)*sn,v=-(x-tx)*sn+(y-base)*cs;
                return canvas.edge(textDistance(letters ? "abc" : "123",u/k,v/k)*k-0.75f*k);
            },[&](float,float,Rgb) {return ink;});
            const float dx=letters ? bx0+7 : bx1-7,dy=by1-4.5f;
            canvas.paint(dx-3,dy-3,dx+3,dy+3,[&](float x,float y) {return canvas.edge(std::hypot(x-dx,y-dy)-1.8f);},
                         [&](float,float,Rgb) {return ink;});
            continue;
        }
        // A dark disc low in its rectangle with a light glyph, and its name arcing over it.
        const float cy=r.y+r.h*0.5f+3,R=16;
        canvas.paint(cx-R-1,cy-R-1,cx+R+1,cy+R+1,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy)-R);},
                     [&](float x,float y,Rgb) {return mix(discTop,discBottom,clamp01((y-cy+R)/(2*R)))*(1-0.05f*clamp01((x-cx)/R));});
        canvas.paint(cx-R,cy-R,cx+R,cy+R,[&](float x,float y) {
            const float u=(x-cx)*19/R,v=(y-cy)*19/R;
            float d;
            if(button.icon==SilkscreenIcon::pilotApplications) {
                // A swoosh curving up to the right into an arrowhead.
                const float a1=degrees(318),c=std::cos(a1),s=std::sin(a1);
                const std::array<std::array<float,2>,3> head{{{2+11*c-6*s,5+11*s+6*c},{2+17*c,5+17*s},{2+5*c,5+5*s}}};
                d=std::min(arc(u,v,2,5,11,degrees(150),a1)-2.4f,polygon(u,v,head));
            } else {
                d=silkscreenDiscGlyph(button.icon,u,v);
            }
            return canvas.edge(d*R/19);
        },[&](float,float,Rgb) {return glyph;});
        // Upper-case label, each letter turned to sit on a circle round the disc.
        const char* label=button.label;
        const float size=0.52f,base=R+2.2f;
        float total=0;
        for(const char* c=label;*c;++c)total+=tg50Glyph(*c).advance*size;
        const float reach=base+6*size+1;
        canvas.paint(cx-reach,cy-reach,cx+reach,cy,[&](float x,float y) {
            float d=1e9f,pen=-total*0.5f;
            for(const char* c=label;*c;++c) {
                const float adv=tg50Glyph(*c).advance*size,a=degrees(-90)+(pen+adv*0.5f)/base;
                pen+=adv;
                const float nx=std::cos(a),ny=std::sin(a),qx=x-cx,qy=y-cy;
                const char one[2]={char(std::toupper(*c)),0};
                d=std::min(d,tg50TextDistance(one,-qx*ny+qy*nx,6*size-(qx*nx+qy*ny-base),size));
            }
            return canvas.edge(d-0.45f);
        },[&](float,float,Rgb) {return ink;});
    }
}

// What's printed on and under each TG50 keyboard key, in tg50Key order (drive 2-7, column
// 0-6): the face, a second character at its lower right, the blue symbol under the key, a red
// one, and a drawn mark for keys without words.
enum class Tg50Mark { none, blueBar, redBar, up, down, left, right, enter };
struct Tg50Legend { const char* face; const char* second; const char* blue; const char* red; Tg50Mark mark; };
const Tg50Legend tg50Legends[42]={
    {"Caps","","","",Tg50Mark::none},{"Q","","1","",Tg50Mark::none},{"W","","2","",Tg50Mark::none},
    {"E","","3","",Tg50Mark::none},{"R","","4","",Tg50Mark::none},{"T","","5","",Tg50Mark::none},
    {"H","","\\","",Tg50Mark::none},
    {"Tab","","","",Tg50Mark::none},{"Y","","6","",Tg50Mark::none},{"U","","7","",Tg50Mark::none},
    {"I","","8","",Tg50Mark::none},{"O","","9","",Tg50Mark::none},{"P","","0","",Tg50Mark::none},
    {"J","","$","",Tg50Mark::none},
    {"Shift","","","",Tg50Mark::none},{"A","","#","",Tg50Mark::none},{"S","","<","",Tg50Mark::none},
    {"D","",">","",Tg50Mark::none},{"F","","(","",Tg50Mark::none},{"G","",")","",Tg50Mark::none},
    {"K","","'","",Tg50Mark::none},
    {"Ctrl","","","",Tg50Mark::none},{"Z","","","",Tg50Mark::none},{"X","","","",Tg50Mark::none},
    {"C","","%","",Tg50Mark::none},{"V","","+","",Tg50Mark::none},{"B","","/","",Tg50Mark::none},
    {"L","","~","",Tg50Mark::none},
    {"","","","",Tg50Mark::blueBar},{"N","","*","",Tg50Mark::none},{"M","","=","",Tg50Mark::none},
    {";",",","","",Tg50Mark::none},{":",".","","",Tg50Mark::none},{"","","","",Tg50Mark::up},
    {"","","","",Tg50Mark::down},
    {"","","","",Tg50Mark::redBar},{"Space","","","",Tg50Mark::none},{"@","_","-","",Tg50Mark::none},
    {"","","","",Tg50Mark::left},{"","","","",Tg50Mark::right},{"","","","",Tg50Mark::enter},
    {"BS","","","Del",Tg50Mark::none},
};
const Rgb tg50Blue{38,78,178},tg50Red{196,44,40};

// A CLIE keyboard key: a domed silver cap drawn inset in r with its legend (tg50Legends' layout),
// dark and amber while held, and the symbols printed under it. Digits under a key print dark when
// darkDigits, blue otherwise; page is the colour of the PgUp and PgDn words.
void paintClieKeyCap(Canvas& canvas, const SDL_Rect& r, float corner, bool held, const Tg50Legend& legend,
                     const SilverKeyLook& caps, float capInset, bool darkDigits, Rgb page) {
    const Rgb ink{62,62,68},glow{226,146,44};
    paintSilverKey(canvas,r,corner,held,DeviceControlIcon::legend,1,caps,false,capInset);
    const float sink=held ? 0.7f : 0,cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f+sink;
    const Rgb face=held ? glow : ink;
    auto text=[&](const char* t,float tx,float ty,float size,float weight,Rgb colour) {
        const float hw=tg50TextWidth(t,size)*0.5f+2,top=ty-2*size,bottom=ty+8*size+1;
        canvas.paint(tx-hw,top,tx+hw,bottom,[&](float x,float y) {
            return canvas.edge(tg50TextDistance(t,x-tx,y-ty,size)-weight);
        },[&](float,float,Rgb) {return colour;});
    };
    if(*legend.second) {
        // Two symbols: one at the upper left, the other at the lower right.
        text(legend.face,r.x+8,r.y+3.5f+sink,1.1f,0.65f,face);
        text(legend.second,r.x+r.w-8,r.y+r.h-11.5f+sink,1.1f,0.65f,face);
    } else if(*legend.face) {
        const bool word=std::strlen(legend.face)>1;
        const float size=word ? 1.05f : 1.45f;
        text(legend.face,cx,cy-3*size,size,word ? 0.6f : 0.75f,face);
    }
    // Shapes for the keys without words: the shift bars, arrows and Enter.
    auto shape=[&](auto distance,Rgb colour) {
        canvas.paint(r.x,r.y,r.x+r.w,r.y+r.h+1,[&](float x,float y) {return canvas.edge(distance(x-cx,y-cy));},
                     [&](float,float,Rgb) {return colour;});
    };
    auto triangle=[&](float dx,float dy,float s) {
        // Points along (dx,dy), centred on the key, s across.
        return [=](float x,float y) {
            const std::array<std::array<float,2>,3> t{{{dx*s*0.6f,dy*s*0.6f},
                {-dx*s*0.4f-dy*s*0.6f,-dy*s*0.4f+dx*s*0.6f},{-dx*s*0.4f+dy*s*0.6f,-dy*s*0.4f-dx*s*0.6f}}};
            return polygon(x,y,t);
        };
    };
    switch(legend.mark) {
        case Tg50Mark::blueBar: case Tg50Mark::redBar: {
            const Rgb c=legend.mark==Tg50Mark::blueBar ? tg50Blue : tg50Red;
            shape([&](float x,float y) {return segment(x,y,-r.w*0.3f,0,r.w*0.3f,0)-1.3f;},held ? c*0.8f : c);
            break;
        }
        case Tg50Mark::up: case Tg50Mark::down: {
            // The arrows page up and down on the red layer.
            const float dir=legend.mark==Tg50Mark::up ? -1 : 1;
            shape([&](float x,float y) {return triangle(0,dir,6)(x,y+3.6f);},face);
            text(dir<0 ? "PgUp" : "PgDn",cx,cy+1.6f,0.62f,0.42f,held ? glow : page);
            break;
        }
        case Tg50Mark::left: case Tg50Mark::right:
            shape(triangle(legend.mark==Tg50Mark::left ? -1 : 1,0,6.4f),face);
            break;
        case Tg50Mark::enter:
            // Return arrow: down from the right, then left to a head.
            shape([&](float x,float y) {
                float d=std::min(segment(x,y,7,-4,7,1.6f),segment(x,y,7,1.6f,-6,1.6f))-0.75f;
                return std::min(d,std::min(segment(x,y,-7.4f,1.6f,-3.8f,-1.6f),segment(x,y,-7.4f,1.6f,-3.8f,4.8f))-0.75f);
            },face);
            break;
        case Tg50Mark::none: break;
    }
    // Printed under the key, towards its right.
    if(*legend.blue)text(legend.blue,r.x+r.w-7,r.y+r.h+3.2f,0.72f,0.5f,
                         darkDigits && std::isdigit(static_cast<unsigned char>(*legend.blue)) ? ink : tg50Blue);
    if(*legend.red)text(legend.red,r.x+r.w-9,r.y+r.h+3.2f,0.72f,0.5f,tg50Red);
}

// Colours of a Jog Dial wheel: dark at its sides, light across its crown, and its outline.
struct JogWheelLook { Rgb side, crown, edge; };

// The CLIÉ Jog Dial and Back on the side tab (clieJogKey), in strip units with ox to the left and
// clipped to the tab: silver up and down keys with chevrons either side of a ridged wheel that
// presses in, then a silver Back key. Every CLIÉ draws it with this look.
const SilverKeyLook clieJogLook{Rgb{92,90,88},Rgb{240,239,236},Rgb{196,194,190},Rgb{14,14,14},Rgb{226,223,216},
                                Rgb{60,60,66},Rgb{50,50,56},1.1f,0.74f};
void paintClieJog(Canvas& canvas, const DeviceControlProfile& profile, int ox, DeviceKeyMask pressed) {
    const SilverKeyLook& keys=clieJogLook;
    const Rgb ink{62,62,68},glow{226,146,44};
    const JogWheelLook look{Rgb{54,62,52},Rgb{170,179,159},Rgb{55,59,51}};
    canvas.clipLeft=profile.sideTab.x;
    canvas.clipRight=profile.sideTab.x+profile.sideTab.w;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    const DeviceButton* jog[3]={nullptr,nullptr,nullptr};const DeviceButton* back=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.key==keyIdJogUp)jog[0]=&b;
        if(b.key==keyIdJogPress)jog[1]=&b;
        if(b.key==keyIdJogDown)jog[2]=&b;
        if(b.key==keyIdBack)back=&b;
    }
    if(jog[0] && jog[1] && jog[2]) {
        for(int part : {0,2}) {
            const auto& button=*jog[part];
            const SDL_Rect r=shifted(button.bounds);
            paintSilverKey(canvas,r,6,down(button.key),button.icon,0.62f,keys,false);
            const float cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f,dir=part ? 1.f : -1.f;
            canvas.paint(cx-6,cy-4,cx+6,cy+4,[&](float x,float y) {
                return canvas.edge(std::min(segment(x,y,cx-4,cy-dir*2,cx,cy+dir*2),
                                            segment(x,y,cx+4,cy-dir*2,cx,cy+dir*2))-0.7f);
            },[&](float,float,Rgb) {return down(button.key) ? glow : ink;});
        }
        const SDL_Rect wheel=shifted(jog[1]->bounds);
        const bool held=down(keyIdJogPress);
        auto d=[&](float x,float y) {return deviceRoundedDistance(wheel,deviceButtonCorner(profile,*jog[1]),x,y);};
        canvas.paint(wheel.x,wheel.y,wheel.x+wheel.w,wheel.y+wheel.h,
            [&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
                const float across=clamp01((x-wheel.x)/wheel.w);
                const float end=clamp01(std::min(y-wheel.y,wheel.y+wheel.h-y)/9);
                const float ridge=0.82f+0.18f*std::cos(y*2.4f);
                Rgb col=mix(look.side,look.crown,std::sin(across*3.14159265f));
                return col*(ridge*(0.65f+0.35f*end)*(held ? 0.62f : 1.f));
            });
        canvas.paint(wheel.x,wheel.y,wheel.x+wheel.w,wheel.y+wheel.h,
            [&](float x,float y) {return canvas.edge(std::fabs(d(x,y)+0.8f)-0.4f)*0.65f;},
            [&](float,float,Rgb) {return look.edge;});
    }
    if(back) {
        const SDL_Rect r=shifted(back->bounds);
        paintSilverKey(canvas,r,deviceButtonCorner(profile,*back),down(keyIdBack),back->icon,0.62f,keys);
    }
}

// Sony PEGA-GC10 game controller: a light silver-grey moulded body with a darker side wall under
// its face, two pale dishes (four round arrow keys with olive rings on the left, A with a red ring
// and B with a blue one on the right), dark grey Home, Menu, X and Y in white collars, the printed
// name and a Hold slide. Strip units.
struct GcLook {
    Rgb faceTop{214,220,230}, faceBottom{170,178,192}, side{124,130,142}, outline{96,100,108};
    Rgb dishTop{164,170,182}, dishBottom{232,236,242};
    Rgb ink{112,116,124}, glow{226,146,44};
    Rgb olive{146,154,58}, red{198,90,56}, blue{54,76,178};
};
const GcLook gcLook{};
float gcSmoothMin(float a, float b, float k) {return 0.5f*(a+b-std::sqrt((a-b)*(a-b)+k*k));}

// A moulded part of the body: d is its outline; the face is the same outline raised by lift, so
// the side wall shows below it.
template <class D>
void paintGcBody(Canvas& canvas, D d, float x0, float y0, float x1, float y1, float lift) {
    const GcLook& look=gcLook;
    canvas.paint(x0-6,y0-lift-4,x1+6,y1+8,[&](float x,float y) {return clamp01((4-d(x,y-3))/8)*0.5f;},
                 [](float,float,Rgb) {return Rgb{34,32,30};});
    canvas.paint(x0-1,y0-1,x1+1,y1+1,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
        return look.side*(0.9f+0.12f*clamp01((y1-y)/lift))+Rgb{3,3,3}*speckle(x*0.4f,y*0.4f);
    });
    canvas.paint(x0-1,y0-1,x1+1,y1+1,[&](float x,float y) {return canvas.edge(std::fabs(d(x,y))-0.4f)*0.8f;},
                 [&](float,float,Rgb) {return look.outline*0.8f;});
    // The face sits lift above the outline's top; t runs 0 to 1 down it.
    auto face=[&](float x,float y) {return d(x,y+lift);};
    const float top=y0-lift,bottom=y1-lift;
    canvas.paint(x0-1,top-1,x1+1,y1+1,[&](float x,float y) {return canvas.edge(face(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-top)/(bottom-top));
        Rgb c=mix(look.faceTop,look.faceBottom,std::pow(t,1.3f));
        // Rounded over at the rim: brighter towards the top edge, darker towards the bottom.
        const float rim=clamp01(1+face(x,y)/3.5f);
        c=c*(1+0.1f*rim*(1-2*t));
        return c+Rgb{4,4,4}*speckle(x*0.6f,y*0.6f);
    });
    canvas.paint(x0-1,top-1,x1+1,y1+1,[&](float x,float y) {
        return canvas.edge(std::fabs(face(x,y)+1.1f)-0.4f)*0.7f*clamp01((top+18-y)/18);
    },[](float,float,Rgb) {return Rgb{252,253,255};});
    canvas.paint(x0-1,top-1,x1+1,y1+1,[&](float x,float y) {return canvas.edge(std::fabs(face(x,y))-0.35f)*0.45f;},
                 [&](float,float,Rgb) {return look.outline;});
}

// A shallow round dish in the face: shaded under its upper rim, lit towards the bottom.
void paintGcDish(Canvas& canvas, float cx, float cy, float r) {
    const GcLook& look=gcLook;
    auto d=[&](float x,float y) {return std::hypot(x-cx,y-cy)-r;};
    canvas.paint(cx-r-2,cy-r-2,cx+r+2,cy+r+2,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
        // Shaded more towards the upper rim, where the face falls away into the dish.
        const float t=clamp01(0.5f+0.5f*(y-cy)/r),rim=clamp01(1+d(x,y)/(r*0.4f));
        const Rgb c=mix(look.dishTop,look.dishBottom,std::pow(t,0.8f));
        return c*(1-0.1f*rim*clamp01(1-2*t));
    });
    // A dark crease round the upper rim and a light one round the lower.
    canvas.paint(cx-r-2,cy-r-2,cx+r+2,cy+r+2,[&](float x,float y) {
        return canvas.edge(std::fabs(d(x,y)+0.4f)-0.45f)*clamp01(0.2f+(cy-y)/r);
    },[&](float,float,Rgb) {return look.outline;});
    canvas.paint(cx-r-2,cy-r-2,cx+r+2,cy+r+2,[&](float x,float y) {
        return canvas.edge(std::fabs(d(x,y)-0.6f)-0.5f)*clamp01((y-cy)/r)*0.9f;
    },[](float,float,Rgb) {return Rgb{250,251,253};});
}

// A round key in its hit circle: a dark groove, a coloured ring (or a white collar for the dark
// keys), then a domed cap that sinks and darkens while held, with its glyph.
template <class Glyph>
void paintGcKey(Canvas& canvas, const SDL_Rect& r, bool dark, Rgb ring, bool held, Glyph glyph) {
    const GcLook& look=gcLook;
    const float cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f,R=r.w*0.5f,sink=held ? 0.7f : 0;
    auto d=[&](float x,float y) {return std::hypot(x-cx,y-cy);};
    const float x0=cx-R-3,y0=cy-R-3,x1=cx+R+3,y1=cy+R+4;
    // Lip of the hole, lit underneath, then the groove.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(std::fabs(d(x,y)-R-0.5f)-0.6f)*clamp01((y-cy)/R+0.2f);},
                 [](float,float,Rgb) {return Rgb{250,251,253};});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y)-R);},[](float,float,Rgb) {return Rgb{78,80,86};});
    const float ringOuter=R-0.9f,ringInner=dark ? R-4.2f : R-2.6f;
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y)-ringOuter);},[&](float,float y,Rgb) {
        const float t=clamp01((y-cy+R)/(2*R));
        return dark ? mix(Rgb{250,250,250},Rgb{196,198,204},t) : mix(ring*1.15f,ring*0.78f,t);
    });
    // The cap, domed and lit from above left.
    const float rc=ringInner-0.4f;
    auto cap=[&](float x,float y) {return std::hypot(x-cx,y-cy-sink)-rc;};
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(cap(x,y));},[&](float x,float y,Rgb) {
        const float ux=(x-cx)/rc,uy=(y-cy-sink)/rc;
        const float light=clamp01(1-((ux+0.3f)*(ux+0.3f)+(uy+0.4f)*(uy+0.4f))*0.55f);
        Rgb c=dark ? mix(Rgb{62,64,70},Rgb{132,135,142},light) : mix(Rgb{196,198,200},Rgb{252,252,250},light);
        c=mix(c*0.82f,c,clamp01(-cap(x,y)/1.6f));
        return held ? c*0.76f : c;
    });
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(cap(x,y)+0.9f)-0.35f)*(held ? 0.15f : 0.55f)*clamp01((cy-y)/rc);
    },[](float,float,Rgb) {return Rgb{255,255,255};});
    const Rgb ink=held ? look.glow : dark ? Rgb{164,168,176} : Rgb{168,170,174};
    canvas.paint(cx-rc,cy-rc+sink,cx+rc,cy+rc+sink,[&](float x,float y) {return canvas.edge(glyph(x-cx,y-cy-sink));},
                 [&](float,float,Rgb) {return ink;});
}

// Text in the TG50 stroke font scaled sx across and sy down, centred on cx with its cap top at y.
float gcText(const char* text, float x, float y, float cx, float top, float sx, float sy, float weight) {
    return tg50TextDistance(text,(x-cx)/sx,(y-top)/sy,1)*std::min(sx,sy)-weight;
}

// Everything on the pad for one arrangement: the keys of section, and the body, dishes and labels
// placed round them. Below draws the whole pad; around draws the grip holding keys between
// x0 and x1.
void paintClieGamepad(Canvas& canvas, const DeviceControlProfile& profile, DeviceKeyMask pressed,
                      DeviceControlSection section, float x0, float x1) {
    const GcLook& look=gcLook;
    auto key=[&](KeyId id) -> const DeviceButton* {
        for(size_t i=0;i<profile.count;++i) {
            const auto& b=profile.buttons[i];
            if(b.key==id && b.section==section && b.bounds.x>=x0 && b.bounds.x<x1)return &b;
        }
        return nullptr;
    };
    auto centre=[](const DeviceButton* b) {return std::pair<float,float>{b->bounds.x+b->bounds.w*0.5f,b->bounds.y+b->bounds.h*0.5f};};
    const bool below=section==DeviceControlSection::below;
    const auto* up=key(keyIdPadUp);const auto* b=key(keyIdPadB);
    // Body: below, the wide body with a lobe under X and Y for the Hold slide; around, one grip.
    if(below) {
        const SDL_Rect main{4,62,312,126},lobe{92,150,136,58};
        paintGcBody(canvas,[&](float x,float y) {
            return gcSmoothMin(deviceRoundedDistance(main,22,x,y),deviceRoundedDistance(lobe,20,x,y),12);
        },4,62,316,208,5);
    } else {
        const SDL_Rect grip{int(x0)+8,62,136,198};
        paintGcBody(canvas,[&](float x,float y) {return deviceRoundedDistance(grip,30,x,y);},x0+8,62,x0+144,260,5);
    }
    // Dishes round the arrows and round A and B.
    if(up) {
        const auto* down=key(keyIdPadDown);
        const auto [ux,uy]=centre(up);const auto [dx,dy]=centre(down);
        paintGcDish(canvas,ux,(uy+dy)*0.5f,(dy-uy)*0.5f+21);
    }
    if(b) {
        const auto* a=key(keyIdPadA);
        const auto [bx,by]=centre(b);const auto [ax,ay]=centre(a);
        paintGcDish(canvas,(ax+bx)*0.5f,(ay+by)*0.5f,std::hypot(bx-ax,by-ay)*0.5f+23);
    }
    auto held=[&](KeyId id) {return (pressed&deviceKeyBit(id))!=0;};
    // Arrow keys: faint moulded triangles pointing out.
    const std::pair<KeyId,std::pair<float,float>> arrows[]={{keyIdPadUp,{0,-1}},{keyIdPadDown,{0,1}},
                                                           {keyIdPadLeft,{-1,0}},{keyIdPadRight,{1,0}}};
    for(const auto& [id,dir]:arrows) {
        const auto* k=key(id);if(!k)continue;
        const float ux=dir.first,uy=dir.second,s=4.2f;
        paintGcKey(canvas,k->bounds,false,look.olive,held(id),[&](float x,float y) {
            const std::array<std::array<float,2>,3> t{{{ux*s,uy*s},{-ux*s*0.4f-uy*s*0.7f,-uy*s*0.4f+ux*s*0.7f},
                                                        {-ux*s*0.4f+uy*s*0.7f,-uy*s*0.4f-ux*s*0.7f}}};
            return polygon(x,y,t)+0.1f;
        });
    }
    // Lettered keys: A and B in their rings, X and Y dark.
    const struct {KeyId id; const char* text; bool dark; Rgb ring;} lettered[]={
        {keyIdPadA,"A",false,look.red},{keyIdPadB,"B",false,look.blue},{keyIdPadX,"X",true,{}},{keyIdPadY,"Y",true,{}},
        {keyIdPadHome,"",true,{}},{keyIdPadMenu,"",true,{}}};
    for(const auto& l:lettered) {
        const auto* k=key(l.id);if(!k)continue;
        const float size=l.dark ? 1.25f : 1.35f;
        paintGcKey(canvas,k->bounds,l.dark,l.ring,held(l.id),[&](float x,float y) {
            if(!*l.text)return 1e9f;
            return gcText(l.text,x,y,0,-3*size,size,size,0.55f);
        });
        // Home and Menu are named underneath.
        if(l.id==keyIdPadHome || l.id==keyIdPadMenu) {
            const auto [cx,cy]=centre(k);
            const char* name=l.id==keyIdPadHome ? "HOME" : "MENU";
            const float top=k->bounds.y+k->bounds.h+3.2f;
            canvas.paint(cx-12,top-1,cx+12,top+5,[&](float x,float y) {return canvas.edge(gcText(name,x,y,cx,top,0.62f,0.55f,0.32f));},
                         [&](float,float,Rgb) {return look.ink;});
        }
    }
    // Hold: a dark track with a silver knob that slides right to hold, showing an amber mark.
    if(const auto* hold=key(keyIdPadHold)) {
        const SDL_Rect t=hold->bounds;
        const bool on=held(keyIdPadHold);
        const float corner=t.h*0.5f;
        canvas.paint(t.x-2,t.y-2,t.x+t.w+2,t.y+t.h+3,[&](float x,float y) {return canvas.edge(std::fabs(deviceRoundedDistance(t,corner,x,y)-0.6f)-0.6f)*clamp01((y-t.y)/t.h);},
                     [](float,float,Rgb) {return Rgb{248,249,251};});
        canvas.paint(t.x-1,t.y-1,t.x+t.w+1,t.y+t.h+1,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(t,corner,x,y));},
                     [&](float,float y,Rgb) {return mix(Rgb{40,42,46},Rgb{82,84,90},clamp01((y-t.y)/t.h));});
        const float mx=t.x+5.5f,my=t.y+t.h*0.5f;
        if(on)canvas.paint(mx-3,my-3,mx+3,my+3,[&](float x,float y) {return canvas.edge(std::hypot(x-mx,y-my)-2.0f);},
                           [&](float,float,Rgb) {return look.glow;});
        const SDL_Rect knob{on ? t.x+t.w-int(t.w*0.55f)-1 : t.x+1,t.y+1,int(t.w*0.55f),t.h-2};
        canvas.paint(knob.x-1,knob.y-1,knob.x+knob.w+1,knob.y+knob.h+1,[&](float x,float y) {
            return canvas.edge(deviceRoundedDistance(knob,knob.h*0.5f,x,y));
        },[&](float x,float y,Rgb) {
            const Rgb c=mix(Rgb{236,238,242},Rgb{150,154,162},clamp01((y-knob.y)/knob.h));
            // Ridges to grip.
            const float rx=x-knob.x-knob.w*0.5f;
            return std::fabs(rx)<knob.w*0.3f ? c*(0.94f+0.06f*std::cos(rx*2.6f)) : c;
        });
        const float lx=t.x+t.w+12,ly=t.y+t.h*0.5f-1.7f;
        canvas.paint(lx-12,ly-1,lx+12,ly+5,[&](float x,float y) {return canvas.edge(gcText("HOLD",x,y,lx,ly,0.62f,0.55f,0.32f));},
                     [&](float,float,Rgb) {return look.ink;});
    }
}

// One TG50 panel beside the screen in landscape, from x0 to x1 and y0 to y1: the TG50's brushed
// body with a grip of the game controller on it.
void paintClieGamepadPanel(Canvas& canvas, const DeviceControlProfile& profile, DeviceKeyMask pressed,
                           float x0, float x1, float y0, float y1) {
    const Rgb body{184,180,171};
    canvas.paint(x0,y0,x1,y1,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        Rgb c=mix(body*1.05f,body*0.84f,std::pow(clamp01((y-y0)/(y1-y0)),1.2f));
        const float t=std::fabs(x-(x0+x1)*0.5f)/((x1-x0)*0.5f);
        c=c+Rgb{5,5,5}*speckle(x*0.05f,y*1.5f)+Rgb{2,2,2}*std::sin(y*5.3f+std::sin(x*0.07f)*1.4f);
        return c*(1-0.08f*t*t);
    });
    paintClieGamepad(canvas,profile,pressed,DeviceControlSection::around,x0,x1);
}

// The jog tab in landscape with the game controller, on the TG50's brushed body: canvas in side
// tab units, upright or turned (Canvas::turned). Streaks run across the window either way; rows is
// the window's height in side tab units, for the light from above. Under or over the screen, a
// dark bezel edge where the bar meets the LCD.
void paintClieJogLandscape(Canvas& canvas, const DeviceControlProfile& profile, DeviceKeyMask pressed,
                           JogLandscape jog, float rows) {
    const Rgb body{184,180,171};
    // Window rows and columns, in side tab units, of a canvas point.
    auto window=[&](float x,float y) {
        return canvas.turned ? std::pair<float,float>{y+canvas.originY,-x-canvas.originX}
                             : std::pair<float,float>{x+canvas.originX,y+canvas.originY};
    };
    const float big=1e5f;
    canvas.paint(-big,-big,big,big,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const auto [wx,wy]=window(x,y);
        const float v=jog==JogLandscape::under ? wy+rows-canvas.h/canvas.s : wy;
        Rgb c=mix(body*1.05f,body*0.84f,std::pow(clamp01(v/rows),1.2f));
        return c+Rgb{5,5,5}*speckle(wx*0.05f,v*1.5f)+Rgb{2,2,2}*std::sin(v*5.3f+std::sin(wx*0.07f)*1.4f);
    });
    if(canvas.turned) {
        // The bezel's edge along the screen side of the bar: the canvas's top under the screen,
        // its bottom over it.
        const float edge=jog==JogLandscape::under ? 0.f : canvas.h/canvas.s;
        canvas.paint(-big,-big,big,big,[&](float x,float y) {
            const float d=std::fabs(window(x,y).second-edge);
            return canvas.edge(d-1.2f);
        },[](float,float,Rgb) {return Rgb{40,40,42};});
    }
    paintClieJog(canvas,profile,0,pressed);
    canvas.clipLeft=-1e9f;canvas.clipRight=1e9f;
}

// CLIE PEG-TG50: brushed champagne-silver body, an app row of round and slim silver keys, a
// silver QWERTY with printed legends and a left-side Jog Dial. The strip canvas is in strip
// units; the side tab canvas, beside the LCD or left of the keyboard, is in side tab units.
void paintTg50Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                       const DeviceControlView& view, const DeviceControlTransform& transform, bool sidebar=false) {
    const int ox=(width-profile.width)/2;
    const float H=view.keyboard ? profile.height : profile.height-profile.keyboardHeight;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    const Rgb background{26,26,28},body{184,180,171};
    // Window background round the body: beside the side tab, and below a hidden keyboard.
    canvas.paint(-canvas.originX,-canvas.originY,canvas.w/canvas.s-canvas.originX,canvas.h/canvas.s-canvas.originY,[](float,float) {return 1.f;},
                 [&](float,float,Rgb) {return background;});
    // Brushed metal: lit from above with fine horizontal streaks.
    auto brushed=[&](float x,float y,float top,float bottom,Rgb base) {
        Rgb c=mix(base*1.05f,base*0.84f,std::pow(clamp01((y-top)/(bottom-top)),1.2f));
        c=c+Rgb{5,5,5}*speckle(x*0.05f,y*1.5f)+Rgb{2,2,2}*std::sin(y*5.3f+std::sin(x*0.07f)*1.4f);
        return c;
    };
    // Canvas units per strip unit, and where the strip's top edge sits on this canvas.
    const float k=sidebar ? transform.scale*profile.unit : 1.f;
    const float top=sidebar ? -transform.sidebarTop*profile.unit : 0.f;
    const float left=-canvas.originX,right=canvas.w/canvas.s-canvas.originX;
    // Texture coordinates in window pixels from the body's top left, shared by both canvases.
    canvas.paint(left,-canvas.originY,right,top+H*k,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float px=sidebar ? x/profile.unit+transform.sidebarLeft : transform.left+x*transform.scale;
        const float py=sidebar ? y/profile.unit+transform.sidebarTop : y*transform.scale;
        const float bodyWidth=transform.left+profile.width*transform.scale;
        const float t=std::fabs(px-bodyWidth*0.5f)/(bodyWidth*0.5f);
        return brushed(px,py,0,H*transform.scale,body)*(1-0.12f*t*t);
    });
    // The screen bezel's lower edge, then the body's foot.
    canvas.paint(left,top,right,top+3*k,[&](float,float y) {return canvas.edge(y-top-1.2f*k);},[](float,float,Rgb) {return Rgb{40,40,42};});
    canvas.paint(left,top,right,top+5*k,[&](float,float y) {return canvas.edge(std::fabs(y-top-2.2f*k)-0.6f*k)*0.8f;},
                 [](float,float,Rgb) {return Rgb{238,236,230};});
    canvas.paint(left,top+(H-3)*k,right,top+H*k,[&](float,float y) {return canvas.edge(std::fabs(y-top-(H-0.8f)*k)-0.8f*k)*0.6f;},
                 [](float,float,Rgb) {return Rgb{96,92,86};});

    const SilverKeyLook keys{Rgb{92,90,88},Rgb{240,239,236},Rgb{196,194,190},Rgb{14,14,14},Rgb{226,223,216},
                             Rgb{60,60,66},Rgb{50,50,56},1.1f,0.74f};
    // Keyboard caps: slightly domed, drawn inside their hit areas so the rows show clear gaps.
    SilverKeyLook caps=keys;caps.dome=0.3f;
    const float capInset=1.3f;
    const Rgb ink{62,62,68};
    // The app row: main keys, or below ones with the game controller attached.
    auto appRow=[](const DeviceButton& b) {
        return b.section==DeviceControlSection::main || (b.section==DeviceControlSection::below && !clieGamepadKey(b.key));
    };
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        if(profile.buttons[i].key==keyIdUp)up=&profile.buttons[i];
        if(profile.buttons[i].key==keyIdDown)dn=&profile.buttons[i];
    }
    // Icons printed above the app keys, and the bar that holds the slim keys.
    auto printed=[&](DeviceControlIcon icon,float cx,float cy,float k) {
        canvas.paint(cx-10*k,cy-10*k,cx+10*k,cy+10*k,[&](float x,float y) {
            return canvas.edge(iconDistance(icon,(x-cx)/k,(y-cy)/k)*k-0.55f);
        },[&](float,float,Rgb) {return ink;});
    };
    if(up && dn) {
        const SDL_Rect a=shifted(up->bounds);
        const float cx=a.x+a.w*0.5f;
        // Scroll mark: a small up and down triangle.
        canvas.paint(cx-5,4,cx+5,17,[&](float x,float y) {
            const std::array<std::array<float,2>,3> t0{{{cx-3,9},{cx+3,9},{cx,5.4f}}},t1{{{cx-3,11.4f},{cx+3,11.4f},{cx,15}}};
            return canvas.edge(std::min(polygon(x,y,t0),polygon(x,y,t1)));
        },[&](float,float,Rgb) {return ink;});
    }
    // Menu and Find marks printed by the round keys, each with a dash towards the bar.
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.key!=keyIdHome && b.key!=keyIdGraffiti)continue;
        const SDL_Rect r=shifted(b.bounds);
        const bool menu=b.key==keyIdHome;
        const float cx=menu ? r.x+r.w+3.5f : r.x-3.5f,cy=10.2f,dash=menu ? 1.f : -1.f;
        canvas.paint(cx-9,cy-5,cx+9,cy+5,[&](float x,float y) {
            float d=segment(x,y,cx+dash*4.8f,cy,cx+dash*7.6f,cy)-0.6f;
            if(menu) {
                // A title bar over three lines.
                d=std::min(d,box(x,y,cx-2.6f,cy-3.6f,cx+2.6f,cy-1.8f));
                for(float ly:{-0.2f,1.6f,3.4f})d=std::min(d,segment(x,y,cx-2.3f,cy+ly,cx+2.3f,cy+ly)-0.42f);
            } else {
                // A magnifier: a ring and its handle.
                d=std::min(d,std::fabs(std::hypot(x-cx-0.7f,y-cy+0.7f)-2.3f)-0.55f);
                d=std::min(d,segment(x,y,cx-0.9f,cy+0.9f,cx-3.4f,cy+3.4f)-0.7f);
            }
            return canvas.edge(d);
        },[&](float,float,Rgb) {return ink;});
    }
    SDL_Rect bar{0,0,0,0};
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(!appRow(b))continue;
        const SDL_Rect r=shifted(b.bounds);
        if(b.key!=keyIdUp && b.key!=keyIdDown)printed(b.icon,r.x+r.w*0.5f,10.2f,b.bounds.w<30 ? 0.52f : 0.5f);
        if(b.bounds.w>30) {
            // The bar spans the slim keys.
            if(!bar.w) bar=r;
            const int x1=std::max(bar.x+bar.w,r.x+r.w),y1=std::max(bar.y+bar.h,r.y+r.h);
            bar.x=std::min(bar.x,r.x);bar.y=std::min(bar.y,r.y);bar.w=x1-bar.x;bar.h=y1-bar.y;
        }
    }
    if(bar.w) {
        const SDL_Rect tray{bar.x-4,bar.y-4,bar.w+8,bar.h+8};
        const float tc=tray.h*0.5f;
        auto d=[&](float x,float y) {return deviceRoundedDistance(tray,tc,x,y);};
        const float x0=tray.x-3,y0=tray.y-3,x1=tray.x+tray.w+3,y1=tray.y+tray.h+4;
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return clamp01((2-d(x,y-1.5f))/4)*0.35f;},
                     [](float,float,Rgb) {return Rgb{60,58,54};});
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float,float y,Rgb) {
            return mix(Rgb{214,212,206},Rgb{150,148,146},clamp01((y-tray.y)/tray.h));
        });
        canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(d(x,y)+1.6f);},[&](float,float y,Rgb) {
            return mix(Rgb{112,114,122},Rgb{150,152,160},clamp01((y-tray.y)/tray.h));
        });
    }
    // Slim keys: silver pills with a pale light line along the middle.
    const SilverKeyLook slim{Rgb{70,70,76},Rgb{236,236,236},Rgb{184,184,188},Rgb{16,16,18},Rgb{170,172,180},
                             ink,ink,1.0f,0.72f};
    auto lightLine=[&](const SDL_Rect& r,float sink,bool held) {
        const float y=r.y+r.h*0.5f+sink,inset=r.h*0.5f+1;
        canvas.paint(r.x,y-2,r.x+r.w,y+2,[&](float x,float yy) {
            return canvas.edge(segment(x,yy,r.x+inset,y,r.x+r.w-inset,y)-0.7f)*(held?0.4f:0.85f);
        },[](float,float,Rgb) {return Rgb{214,232,250};});
    };
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(!appRow(b) || b.key==keyIdUp || b.key==keyIdDown)continue;
        const SDL_Rect r=shifted(b.bounds);
        const bool held=down(b.key);
        const float corner=deviceButtonCorner(profile,b);
        if(b.bounds.w<30) {
            // Round dimpled key in a dark ring.
            const SDL_Rect dome{r.x+2,r.y+2,r.w-4,r.h-4};
            canvas.paint(r.x-1,r.y-1,r.x+r.w+1,r.y+r.h+2,[&](float x,float y) {
                return canvas.edge(deviceRoundedDistance(r,corner,x,y));
            },[](float,float,Rgb) {return Rgb{84,82,80};});
            paintSilverKey(canvas,dome,dome.w*0.5f,held,b.icon,1,keys,false);
            const float cx=dome.x+dome.w*0.5f,cy=dome.y+dome.h*0.5f+(held?0.7f:0);
            canvas.paint(cx-7,cy-7,cx+7,cy+7,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy)-5.2f);},
                         [&](float x,float y,Rgb p) {return p*(0.86f+0.1f*clamp01((y-cy+5)/10)+0.02f*(x-cx)/5);});
            canvas.paint(cx-7,cy-7,cx+7,cy+7,[&](float x,float y) {
                return canvas.edge(std::fabs(std::hypot(x-cx,y-cy)-5.4f)-0.3f)*0.6f*clamp01((y-cy)/5);
            },[](float,float,Rgb) {return Rgb{252,252,250};});
            continue;
        }
        paintSilverKey(canvas,r,corner,held,b.icon,1,slim,false);
        lightLine(r,held?0.7f:0,held);
    }
    if(up && dn) {
        // The scroll rocker: one pill split across its middle; a held half sinks and darkens.
        const SDL_Rect a=shifted(up->bounds),b=shifted(dn->bounds);
        // Drawn on the shape the two halves hit-test against.
        const SDL_Rect pill=up->shape.w>0 ? shifted(up->shape) : SDL_Rect{a.x,a.y,a.w,b.y+b.h-a.y};
        const float corner=deviceButtonCorner(profile,*up);
        paintSilverKey(canvas,pill,corner,false,DeviceControlIcon::up,1,slim,false);
        for(int half=0;half<2;++half) {
            if(!down(half ? keyIdDown : keyIdUp))continue;
            const float top=half ? b.y : a.y-2,bottom=half ? b.y+b.h+2 : a.y+a.h;
            canvas.paint(pill.x,top,pill.x+pill.w,bottom,[&](float x,float y) {
                return canvas.edge(deviceRoundedDistance(pill,corner,x,y)+0.3f);
            },[&](float,float y,Rgb p) {return p*(half ? 0.66f : 0.66f+0.1f*clamp01((y-a.y)/a.h));});
        }
        lightLine(pill,0,false);
        // The split.
        canvas.paint(pill.x,b.y-1,pill.x+pill.w,b.y+1,[&](float x,float y) {
            return canvas.edge(std::fabs(y-b.y)-0.35f)*canvas.edge(deviceRoundedDistance(pill,corner,x,y)+1.5f)*0.7f;
        },[](float,float,Rgb) {return Rgb{90,90,96};});
    }

    // The game controller where the keyboard was.
    if(!sidebar && profile.panelWidth>0)paintClieGamepad(canvas,profile,pressed,DeviceControlSection::below,0,float(profile.width));

    // Keyboard: silver keys with dark legends that light amber while held, blue and red
    // symbols printed on the body under them.
    if(view.keyboard) {
        for(size_t i=0;i<profile.count;++i) {
            const auto& b=profile.buttons[i];
            if(b.section!=DeviceControlSection::keyboard)continue;
            const int index=b.key-keyIdKeyboard;
            if(index<0 || index>=42)continue;
            paintClieKeyCap(canvas,shifted(b.bounds),deviceButtonCorner(profile,b),down(b.key),tg50Legends[index],caps,
                            capInset,true,tg50Red);
        }
    }

    // The side controls use the same body paint and texture coordinates as the keyboard.
    // Clipped to the tab. Each key's groove and lip reach 2.3 units out, inside its 4 unit margins.
    if(sidebar && view.sideTab && profile.sideTabWidth>0) {
        paintClieJog(canvas,profile,ox,pressed);
    }
}

// CLIE PEG-T415: light silver metal lit from above. Under the LCD a black surround holds a dark
// brushed metal strip with the key icons stamped on it, then four wide, flat chrome slats edge to
// edge round a narrow rocker split across its middle. The side tab canvas (sidebar) is the same
// metal beside the LCD, with the Jog Dial and Back.
const Rgb t415Body{186,188,191};

// Brightness down a T415 chrome slat, t 0 at its top to 1 at its bottom: a shaded top edge, a
// bright upper ridge, a darker step, a bright lower ridge and a dark foot.
float t415Chrome(float t) {
    auto band=[](float t,float a,float b,float soft) {return clamp01((t-a)/soft)*clamp01((b-t)/soft);};
    return 0.22f+0.7f*band(t,0.2f,0.48f,0.06f)*(1-0.25f*(t-0.2f)/0.28f)+0.2f*band(t,0.48f,0.74f,0.05f)
           +0.62f*band(t,0.74f,0.95f,0.05f);
}

void paintT415Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                       bool sidebar=false, bool besideTab=false) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    const float left=-canvas.originX,right=canvas.w/canvas.s-canvas.originX;
    const float top=-canvas.originY,bottom=canvas.h/canvas.s-canvas.originY;
    // Metal with fine horizontal brushing, lit from above below the LCD; the side tab shades
    // towards the body's left edge.
    canvas.paint(left,top,right,bottom,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        Rgb c=sidebar ? t415Body*(0.9f+0.1f*clamp01((x-left)/16))
                      : mix(t415Body,t415Body*0.84f,std::pow(clamp01(y/H),1.3f));
        return c+Rgb{4,4,4}*speckle(x*0.05f,y*1.5f)+Rgb{2,2,2}*std::sin(y*5.3f+std::sin(x*0.07f)*1.4f);
    });
    if(sidebar) {
        // The LCD bezel's left edge, then the Jog Dial and Back clipped to the tab.
        canvas.paint(right-3,top,right,bottom,[&](float x,float) {return canvas.edge(std::fabs(x-right+1)-0.8f)*0.7f;},
                     [](float,float,Rgb) {return Rgb{58,60,64};});
        if(profile.sideTabWidth>0) {
            paintClieJog(canvas,profile,ox,pressed);
        }
        return;
    }
    // The black surround carries on from round the LCD and ends in rounded corners, with a
    // bright chamfer on the metal below it. Beside the side tab it runs on into the tab, which
    // rounds the left corner.
    const SDL_Rect surround=besideTab ? SDL_Rect{ox-40,-20,profile.width+40,112} : SDL_Rect{ox,-20,profile.width,112};
    auto ds=[&](float x,float y) {return deviceRoundedDistance(surround,12,x,y);};
    canvas.paint(left,0,right,H,[&](float x,float y) {
        return canvas.edge(std::fabs(ds(x,y)-1.2f)-0.8f)*clamp01((y-60)/20);
    },[](float,float,Rgb) {return Rgb{236,237,239};});
    canvas.paint(left,0,right,H,[&](float x,float y) {return canvas.edge(ds(x,y));},[&](float x,float y,Rgb) {
        return Rgb{22,22,24}+Rgb{3,3,3}*speckle(x,y);
    });

    // The metal strip: dark brushed metal, lit along its top edge.
    const SDL_Rect strip{ox+4,3,profile.width-8,34};
    auto dm=[&](float x,float y) {return deviceRoundedDistance(strip,2,x,y);};
    canvas.paint(strip.x,strip.y,strip.x+strip.w,strip.y+strip.h,[&](float x,float y) {return canvas.edge(dm(x,y));},
                 [&](float x,float y,Rgb) {
        const float t=clamp01((y-strip.y)/strip.h);
        Rgb c=mix(Rgb{128,121,112},Rgb{92,87,80},t);
        c=c+Rgb{14,14,14}*speckle(x*0.04f,y*2)+Rgb{7,7,7}*std::sin(y*4.1f+std::sin(x*0.05f)*1.7f);
        // Darker towards its ends.
        const float e=std::fabs(x-ox-profile.width*0.5f)/(profile.width*0.5f);
        return c*(1-0.3f*std::pow(e,4.f));
    });
    canvas.paint(strip.x,strip.y,strip.x+strip.w,strip.y+3,[&](float,float y) {
        return canvas.edge(std::fabs(y-strip.y-0.6f)-0.4f)*0.6f;
    },[](float,float,Rgb) {return Rgb{170,166,160};});

    // Each key's icon stamped dark into the strip above it, lit along its lower edge; arrows over
    // and under the rocker.
    const Rgb stamp{30,28,26};
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.section!=DeviceControlSection::main || b.key==keyIdUp || b.key==keyIdDown)continue;
        const SDL_Rect k=shifted(b.bounds);
        const float cx=k.x+k.w*0.5f,cy=strip.y+strip.h*0.5f-1,s=1.35f;
        auto di=[&](float x,float y) {return iconDistance(b.icon,(x-cx)/s,(y-cy)/s)*s-0.55f*s;};
        canvas.paint(cx-14,cy-14,cx+14,cy+14,[&](float x,float y) {return canvas.edge(di(x,y-0.8f))*0.5f;},
                     [](float,float,Rgb) {return Rgb{176,170,160};});
        canvas.paint(cx-14,cy-14,cx+14,cy+14,[&](float x,float y) {return canvas.edge(di(x,y));},
                     [&](float,float,Rgb) {return stamp;});
    }
    const float mid=ox+profile.width*0.5f,sb=float(strip.y+strip.h);
    const std::array<std::array<float,2>,3> upMark{{{mid-4,sb-3},{mid+4,sb-3},{mid,sb-9}}};
    canvas.paint(mid-6,strip.y,mid+6,strip.y+strip.h,[&](float x,float y) {return canvas.edge(polygon(x,y,upMark));},
                 [&](float,float,Rgb) {return stamp;});

    // The slat row's dark well.
    const SDL_Rect row{ox+2,38,profile.width-4,42};
    canvas.paint(row.x,row.y,row.x+row.w,row.y+row.h,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(row,3,x,y));},
                 [](float,float,Rgb) {return Rgb{10,10,11};});
    // A chrome slat or rocker half: horizontal ridges, a cooler tint in the dark steps and a glint
    // towards each end. Held keys sink a little and darken.
    auto chrome=[&](const SDL_Rect& r,float corner,bool held,float y0,float y1) {
        const float sink=held ? 0.8f : 0;
        auto d=[&](float x,float y) {return std::max(deviceRoundedDistance(r,corner,x,y-sink),std::max(y0-y,y-y1));};
        canvas.paint(r.x,y0,r.x+r.w,y1+1,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
            const float v=t415Chrome(clamp01((y-sink-r.y)/r.h));
            const float across=(x-r.x)/r.w,glint=0.06f*std::sin(across*3.14159265f*2+0.6f);
            Rgb c=Rgb{238,240,244}*clamp01(v+glint)+Rgb{0,2,6}*(1-v);
            c=mix(c*0.6f,c,clamp01(-d(x,y)/1.5f));
            return held ? c*0.68f : c;
        });
    };
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.section!=DeviceControlSection::main || b.key==keyIdUp || b.key==keyIdDown)continue;
        const SDL_Rect k=shifted(b.bounds);
        chrome(k,deviceButtonCorner(profile,b),down(b.key),float(k.y)-1,float(k.y+k.h)+1);
    }

    // The rocker: a narrow chrome key between two thin bright posts, rocking at its middle,
    // with a down arrow on the ledge below it.
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        if(profile.buttons[i].key==keyIdUp)up=&profile.buttons[i];
        if(profile.buttons[i].key==keyIdDown)dn=&profile.buttons[i];
    }
    if(!up || !dn)return;
    const SDL_Rect shape=shifted(up->shape),b=shifted(dn->bounds);
    const float split=float(b.y);
    for(float px:{shape.x-2.5f,shape.x+shape.w+2.5f}) {
        canvas.paint(px-2,row.y,px+2,row.y+row.h,[&](float x,float y) {
            return canvas.edge(std::max(std::fabs(x-px)-0.8f,std::fabs(y-row.y-row.h*0.5f)-row.h*0.5f+2));
        },[&](float,float y,Rgb) {return Rgb{220,222,226}*(0.55f+0.45f*t415Chrome(clamp01((y-row.y)/row.h)));});
    }
    chrome(shape,deviceButtonCorner(profile,*up),down(keyIdUp),float(shape.y)-1,split-0.5f);
    chrome(shape,deviceButtonCorner(profile,*up),down(keyIdDown),split+0.5f,float(shape.y+shape.h)+1);
    const float rb=float(row.y+row.h);
    const std::array<std::array<float,2>,3> downMark{{{mid-4,rb+3},{mid+4,rb+3},{mid,rb+8}}};
    canvas.paint(mid-6,rb,mid+6,rb+10,[&](float x,float y) {return canvas.edge(polygon(x,y,downMark));},
                 [&](float,float,Rgb) {return Rgb{150,148,146};});
}

// T415 and N710C side tab beside the silkscreen and strip, in side tab units: the black body they sit in,
// with the silkscreen's dark top edge, then the strip's metal foot under one rounded bottom
// corner. stripTop is the strip's top on this canvas and k its window pixels per strip unit.
void paintT415BesideTab(Canvas& canvas, const DeviceControlProfile& profile, DeviceKeyMask pressed,
                        float stripTop, float k, Rgb body=t415Body) {
    const float left=-canvas.originX,right=canvas.w/canvas.s-canvas.originX;
    const float top=-canvas.originY,bottom=canvas.h/canvas.s-canvas.originY;
    const float H=profile.height;
    canvas.paint(left,top,right,bottom,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float sy=(y-stripTop)/k;
        Rgb c=mix(body,body*0.84f,std::pow(clamp01(sy/H),1.3f));
        return c+Rgb{4,4,4}*speckle(x*0.05f,sy*1.5f)+Rgb{2,2,2}*std::sin(sy*5.3f+std::sin(x*0.07f)*1.4f);
    });
    // The surround as on the strip, its bottom at strip row 92, open to the right and above.
    const float x0=left,x1=right+40,y0=top-40,y1=stripTop+92*k,radius=12*k;
    auto ds=[&](float x,float y) {
        const float qx=std::fabs(x-(x0+x1)*0.5f)-(x1-x0)*0.5f+radius,qy=std::fabs(y-(y0+y1)*0.5f)-(y1-y0)*0.5f+radius;
        return std::hypot(std::max(qx,0.f),std::max(qy,0.f))+std::min(std::max(qx,qy),0.f)-radius;
    };
    canvas.paint(left,top,right,bottom,[&](float x,float y) {
        return canvas.edge(std::fabs(ds(x,y)-1.2f*k)-0.8f*k)*clamp01((y-stripTop-60*k)/(20*k));
    },[](float,float,Rgb) {return Rgb{236,237,239};});
    // Beside the silkscreen the body takes the panel's shading at its edge, below it the surround's.
    canvas.paint(left,top,right,bottom,[&](float x,float y) {return canvas.edge(ds(x,y));},[&](float x,float y,Rgb) {
        if(y<stripTop)return mix(Rgb{26,27,30},Rgb{16,17,19},clamp01((y-top)/(stripTop-top)))*0.95f;
        return Rgb{22,22,24}+Rgb{3,3,3}*speckle(x,y);
    });
    // The silkscreen's top edge carried across, at its scale.
    canvas.paint(left,top,right,top+1.5f*k,[&](float,float y) {return canvas.edge(y-top-0.6f*k);},[](float,float,Rgb) {return Rgb{6,6,7};});
    canvas.paint(left,top+k,right,top+3.5f*k,[&](float,float y) {return canvas.edge(std::fabs(y-top-2.2f*k)-0.5f*k)*0.8f;},
                 [](float,float,Rgb) {return Rgb{86,88,94};});
    if(profile.sideTabWidth>0) {
        paintClieJog(canvas,profile,0,pressed);
    }
}

// CLIE PEG-N710C: satin silver lit from above. Under the silkscreen the black surround (as on the
// T415, ending at strip row 92) holds a chrome band, then a dark well with four oval silver keys
// in chrome collars round an hourglass rocker. The side tab canvas (sidebar) is the same metal
// beside the LCD, with the headphone and remote jack above the Jog Dial and the Hold slide below
// Back.
const Rgb n710cBody{198,200,204};

void paintN710cControls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                        bool sidebar=false, bool besideTab=false) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    const float left=-canvas.originX,right=canvas.w/canvas.s-canvas.originX;
    const float top=-canvas.originY,bottom=canvas.h/canvas.s-canvas.originY;
    canvas.paint(left,top,right,bottom,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        Rgb c=sidebar ? n710cBody*(0.9f+0.1f*clamp01((x-left)/16))
                      : mix(n710cBody,n710cBody*0.84f,std::pow(clamp01(y/H),1.3f));
        return c+Rgb{4,4,4}*speckle(x*0.05f,y*1.5f)+Rgb{2,2,2}*std::sin(y*5.3f+std::sin(x*0.07f)*1.4f);
    });
    if(sidebar) {
        canvas.paint(right-3,top,right,bottom,[&](float x,float) {return canvas.edge(std::fabs(x-right+1)-0.8f)*0.7f;},
                     [](float,float,Rgb) {return Rgb{58,60,64};});
        if(profile.sideTabWidth<=0)return;
        const float cx=ox+profile.sideTab.x+profile.sideTab.w*0.5f;
        // The jack, near the top of the side: a dark hole in a bright ring.
        const float jy=top+16;
        canvas.paint(cx-9,jy-9,cx+9,jy+9,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-jy)-6.5f);},
                     [&](float,float y,Rgb) {return mix(Rgb{244,245,248},Rgb{132,134,140},clamp01((y-jy+6)/12));});
        canvas.paint(cx-9,jy-9,cx+9,jy+9,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-jy)-3.8f);},
                     [](float,float,Rgb) {return Rgb{14,14,16};});
        // Hold: a dark slot under Back with its light knob at the top, unlocked.
        const float hy=float(profile.sideTab.y+184);
        const SDL_Rect slot{int(cx-4),int(hy),8,20},knob{int(cx-5),int(hy),10,10};
        canvas.paint(cx-7,hy-2,cx+7,hy+23,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(slot,4,x,y));},
                     [](float,float,Rgb) {return Rgb{40,40,44};});
        canvas.paint(cx-7,hy-2,cx+7,hy+13,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(knob,3,x,y));},
                     [&](float x,float y,Rgb) {
            const Rgb c=mix(Rgb{240,240,244},Rgb{150,152,158},clamp01((y-hy)/10));
            return c*(1-0.25f*float(std::fmod(std::fabs(y-hy),2.5f)<0.8f && std::fabs(x-cx)<3.4f));
        });
        paintClieJog(canvas,profile,ox,pressed);
        return;
    }
    // The black surround from round the silkscreen, rounded at its foot, with a bright chamfer.
    const SDL_Rect surround=besideTab ? SDL_Rect{ox-40,-20,profile.width+40,112} : SDL_Rect{ox,-20,profile.width,112};
    auto ds=[&](float x,float y) {return deviceRoundedDistance(surround,12,x,y);};
    canvas.paint(left,0,right,H,[&](float x,float y) {
        return canvas.edge(std::fabs(ds(x,y)-1.2f)-0.8f)*clamp01((y-60)/20);
    },[](float,float,Rgb) {return Rgb{240,241,243};});
    canvas.paint(left,0,right,H,[&](float x,float y) {return canvas.edge(ds(x,y));},[&](float x,float y,Rgb) {
        return Rgb{20,20,22}+Rgb{3,3,3}*speckle(x,y);
    });
    // Chrome band: bright ridges along it, plain where the real one carries the logo.
    const SDL_Rect band{ox+6,3,profile.width-12,27};
    canvas.paint(band.x,band.y,band.x+band.w,band.y+band.h,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(band,2,x,y));
    },[&](float x,float y,Rgb) {
        const float v=t415Chrome(clamp01((y-band.y)/band.h));
        const float e=std::fabs(x-ox-profile.width*0.5f)/(profile.width*0.5f);
        return (Rgb{236,238,242}*clamp01(0.25f+0.8f*v)+Rgb{0,2,6}*(1-v))*(1-0.25f*std::pow(e,4.f));
    });
    // The well the keys sit in, shaded under its top edge.
    const SDL_Rect well{ox+6,33,profile.width-12,55};
    canvas.paint(well.x,well.y,well.x+well.w,well.y+well.h,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(well,8,x,y));
    },[&](float,float y,Rgb) {return mix(Rgb{6,6,7},Rgb{30,30,34},clamp01((y-well.y)/well.h));});

    // Oval keys in bright collars, with blue icons.
    const SilverKeyLook keys{Rgb{18,18,20},Rgb{238,240,244},Rgb{168,172,180},Rgb{16,16,18},Rgb{110,112,118},
                             Rgb{64,74,170},Rgb{44,52,130},1.0f,0.7f,0.3f};
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.section!=DeviceControlSection::main || b.key==keyIdUp || b.key==keyIdDown)continue;
        const SDL_Rect r=shifted(b.bounds);
        const SDL_Rect collar{r.x-3,r.y-3,r.w+6,r.h+6};
        canvas.paint(collar.x-1,collar.y-1,collar.x+collar.w+1,collar.y+collar.h+1,[&](float x,float y) {
            return canvas.edge(deviceRoundedDistance(collar,collar.h*0.5f,x,y));
        },[&](float,float y,Rgb) {
            return Rgb{226,228,232}*(0.45f+0.55f*t415Chrome(clamp01((y-collar.y)/collar.h)));
        });
        paintSilverKey(canvas,r,r.h*0.5f,down(b.key),b.icon,0.85f,keys);
    }

    // The rocker: an hourglass of chrome split at its waist, an arrow on each half; a held half
    // darkens.
    const DeviceButton* up=nullptr;
    for(size_t i=0;i<profile.count;++i)if(profile.buttons[i].key==keyIdUp)up=&profile.buttons[i];
    if(!up)return;
    const SDL_Rect shape=shifted(up->shape);
    const float x0=shape.x,x1=shape.x+shape.w,y0=shape.y,y1=shape.y+shape.h,ym=y0+shape.h*0.5f,pinch=7;
    for(int half=0;half<2;++half) {
        const std::array<std::array<float,2>,4> part=half
            ? std::array<std::array<float,2>,4>{{{x0+pinch,ym+0.7f},{x1-pinch,ym+0.7f},{x1,y1},{x0,y1}}}
            : std::array<std::array<float,2>,4>{{{x0,y0},{x1,y0},{x1-pinch,ym-0.7f},{x0+pinch,ym-0.7f}}};
        const bool held=down(half ? keyIdDown : keyIdUp);
        const float a=half ? ym : y0,b=half ? y1 : ym;
        canvas.paint(x0-1,a-1,x1+1,b+1,[&](float x,float y) {return canvas.edge(polygon(x,y,part)+0.3f);},
                     [&](float x,float y,Rgb) {
            const float t=clamp01((y-a)/(b-a)),v=half ? 0.35f+0.6f*t415Chrome(t*0.5f+0.45f) : 0.4f+0.6f*t415Chrome(t*0.55f);
            Rgb c=Rgb{236,238,242}*v;
            c=mix(c*0.62f,c,clamp01(-polygon(x,y,part)/1.6f));
            return held ? c*0.66f : c;
        });
        const float cy=half ? ym+(y1-ym)*0.5f+1 : y0+(ym-y0)*0.5f-1,dir=half ? 1.f : -1.f,sink=held ? 0.7f : 0;
        const float mx=x0+shape.w*0.5f;
        canvas.paint(x0,a,x1,b,[&](float x,float y) {
            y-=sink;
            return canvas.edge(std::min(segment(x,y,mx-5,cy-dir*2.4f,mx,cy+dir*2.4f),
                                        segment(x,y,mx+5,cy-dir*2.4f,mx,cy+dir*2.4f))-0.8f);
        },[&](float,float,Rgb) {return Rgb{40,44,56};});
    }
}

// What's printed on and under each NX70V key, in nx70vKey order, laid out as tg50Legends: the face
// (or two symbols), the blue symbol under the key and the drawn marks. The digits print blue.
const Tg50Legend nx70vLegends[42]={
    {"Q","","1","",Tg50Mark::none},{"W","","2","",Tg50Mark::none},{"E","","3","",Tg50Mark::none},
    {"R","","4","",Tg50Mark::none},{"T","","5","",Tg50Mark::none},{"Y","","6","",Tg50Mark::none},
    {"U","","7","",Tg50Mark::none},{"I","","8","",Tg50Mark::none},{"O","","9","",Tg50Mark::none},
    {"P","","0","",Tg50Mark::none},
    {"A","","~","",Tg50Mark::none},{"S","","!","",Tg50Mark::none},{"D","","%","",Tg50Mark::none},
    {"F","","\"","",Tg50Mark::none},{"G","","'","",Tg50Mark::none},{"H","","(","",Tg50Mark::none},
    {"J","",")","",Tg50Mark::none},{"K","","\\","",Tg50Mark::none},{"L","","-","",Tg50Mark::none},
    {"Tab","","","",Tg50Mark::none},{"Z","","@","",Tg50Mark::none},{"X","","+","",Tg50Mark::none},
    {"C","","*","",Tg50Mark::none},{"V","","#","",Tg50Mark::none},{"B","","$","",Tg50Mark::none},
    {"N","","_","",Tg50Mark::none},{"M","","/","",Tg50Mark::none},{"BS","","Del","",Tg50Mark::none},
    {"Ctrl","","","",Tg50Mark::none},{"Fn","","","",Tg50Mark::none},{"Alt","","","",Tg50Mark::none},
    {"<",",","","",Tg50Mark::none},{">",".","?","",Tg50Mark::none},{":",";","&","",Tg50Mark::none},
    {"","","","",Tg50Mark::up},{"","","=","",Tg50Mark::enter},
    {"Shift","","","",Tg50Mark::none},{"Space","","","",Tg50Mark::none},{"","","","",Tg50Mark::left},
    {"","","","",Tg50Mark::down},{"","","","",Tg50Mark::right},{"Caps","","Num","",Tg50Mark::none},
};

// CLIE PEG-NX70V: pale satin silver. The lid's lower lip, the hinge barrel between the lid's arms
// with the camera lens at its left, then the base: a flat grey panel with the round app keys and
// rocker in bright collars, and the keyboard's lighter tray of round silver keys. The side tab
// canvas (sidebar) is the lid beside the LCD or the base left of the keyboard. Strip rows map to
// y=top+row*k on either canvas, as for the TG50.
const Rgb nx70vBody{204,206,210};

void paintNx70vControls(Canvas& canvas, const DeviceControlProfile& profile, DeviceKeyMask pressed,
                        const DeviceControlView& view, const DeviceControlTransform& transform, bool sidebar=false) {
    const float H=view.keyboard ? profile.height : profile.height-profile.keyboardHeight;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    const float k=sidebar ? transform.scale*profile.unit : 1.f;
    const float top=sidebar ? -transform.sidebarTop*profile.unit : 0.f;
    const float left=-canvas.originX,right=canvas.w/canvas.s-canvas.originX;
    const float ctop=-canvas.originY,cbottom=canvas.h/canvas.s-canvas.originY;
    const bool besideLcd=sidebar && !deviceSideTabBelowScreen(profile,view);
    auto row=[&](float r) {return top+r*k;};
    canvas.paint(left,ctop,right,cbottom,[](float,float) {return 1.f;},[](float,float,Rgb) {return Rgb{26,26,28};});
    auto metal=[&](float x,float y,float shade) {
        const Rgb c=nx70vBody*shade;
        return c+Rgb{4,4,4}*speckle(x*0.05f,y*1.5f)+Rgb{2,2,2}*std::sin(y*4.7f+std::sin(x*0.06f)*1.3f);
    };
    if(besideLcd) {
        // The lid beside the LCD, shading towards its edge, and the bezel's left edge.
        canvas.paint(left,ctop,right,cbottom,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
            return metal(x,y,0.9f+0.1f*clamp01((x-left)/16));
        });
        canvas.paint(right-3,ctop,right,cbottom,[&](float x,float) {return canvas.edge(std::fabs(x-right+1)-0.8f)*0.7f;},
                     [](float,float,Rgb) {return Rgb{58,60,64};});
        paintClieJog(canvas,profile,0,pressed);
        return;
    }
    // The base from under the barrel to its foot, lit from above.
    const float b0=row(44),b1=row(H);
    canvas.paint(left,b0,right,b1,[&](float,float y) {
        return canvas.edge(std::max(b0-y,y-b1+0.5f*k));
    },[&](float x,float y,Rgb) {return metal(x,y,1.02f-0.14f*std::pow(clamp01((y-b0)/(b1-b0)),1.3f));});
    canvas.paint(left,b1-3*k,right,b1,[&](float,float y) {return canvas.edge(std::fabs(y-b1+1.2f*k)-0.7f*k)*0.6f;},
                 [](float,float,Rgb) {return Rgb{110,112,118};});
    // The lid's lower lip, then the barrel between the lid's arms, which reach down to its foot.
    const float l1=row(6),c0=row(8),c1=row(44);
    canvas.paint(left,row(0),right,l1,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        return metal(x,y,0.94f-0.2f*clamp01((y-row(0))/(l1-row(0))));
    });
    canvas.paint(left,c0,right,c1,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float t=clamp01((y-c0)/(c1-c0));
        return metal(x,y,0.42f+0.62f*std::pow(std::sin(t*3.14159265f),0.7f));
    });
    const float arm=16*k;
    for(int side=0;side<2;++side) {
        if(sidebar && side)continue;
        const float e=side ? right : left,rr=6*k;
        canvas.paint(e-arm,l1-2*k,e+arm,c1+3*k,[&](float x,float y) {
            return canvas.edge(box(x,y,e-arm+rr,row(0)+rr,e+arm-rr,c1+2*k-rr)-rr);
        },
                     [&](float x,float y,Rgb) {return metal(x,y,0.96f-0.12f*clamp01(std::fabs(x-e)/arm));});
    }
    if(sidebar) {
        paintClieJog(canvas,profile,0,pressed);
        return;
    }
    // The camera: a dark block with a lens in a bright ring, and the REC light by it.
    const SDL_Rect cam{30,12,48,28};
    canvas.paint(28,10,80,42,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(cam,5,x,y)-1.2f);},
                 [](float,float y,Rgb) {return Rgb{230,232,236}*(0.6f+0.4f*clamp01((y-10)/16));});
    canvas.paint(28,10,80,42,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(cam,5,x,y));},
                 [](float,float y,Rgb) {return mix(Rgb{40,42,48},Rgb{8,8,10},clamp01((y-12)/28));});
    canvas.paint(40,12,68,40,[&](float x,float y) {return canvas.edge(std::fabs(std::hypot(x-54,y-26)-8.5f)-1.1f);},
                 [](float,float,Rgb) {return Rgb{176,180,188};});
    canvas.paint(40,12,68,40,[&](float x,float y) {return canvas.edge(std::hypot(x-56.5f,y-23.5f)-2.2f)*0.8f;},
                 [](float,float,Rgb) {return Rgb{120,140,170};});
    canvas.paint(92,20,100,32,[&](float x,float y) {return canvas.edge(segment(x,y,96,22,96,30)-1.4f);},
                 [](float,float,Rgb) {return Rgb{40,30,30};});

    // The app key panel: flat, a little darker, with a light edge along its foot.
    const SDL_Rect panel{24,52,272,94};
    canvas.paint(panel.x-2,panel.y-2,panel.x+panel.w+2,panel.y+panel.h+3,[&](float x,float y) {
        return canvas.edge(std::fabs(deviceRoundedDistance(panel,14,x,y-1)-0.6f)-0.5f)*clamp01((y-panel.y-panel.h*0.5f)/20);
    },[](float,float,Rgb) {return Rgb{244,245,248};});
    canvas.paint(panel.x-1,panel.y-1,panel.x+panel.w+1,panel.y+panel.h+1,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(panel,14,x,y));
    },[&](float x,float y,Rgb) {return metal(x,y,0.9f-0.04f*clamp01((y-panel.y)/panel.h));});
    const SilverKeyLook keys{Rgb{70,72,78},Rgb{246,247,250},Rgb{184,188,196},Rgb{12,12,14},Rgb{250,250,252},
                             Rgb{70,72,80},Rgb{54,56,62},0.9f,0.7f,0.3f};
    auto collar=[&](const SDL_Rect& r) {
        const float cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f,R=r.w*0.5f+3;
        canvas.paint(cx-R-1,cy-R-1,cx+R+1,cy+R+2,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy)-R);},
                     [&](float,float y,Rgb) {return Rgb{232,234,238}*(0.5f+0.5f*t415Chrome(clamp01((y-cy+R)/(2*R))));});
    };
    const DeviceButton* up=nullptr;const DeviceButton* dn=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.key==keyIdUp)up=&b;
        if(b.key==keyIdDown)dn=&b;
        if(b.section!=DeviceControlSection::main || b.key==keyIdUp || b.key==keyIdDown)continue;
        collar(b.bounds);
        paintSilverKey(canvas,b.bounds,b.bounds.w*0.5f,down(b.key),b.icon,0.72f,keys);
    }
    if(up && dn) {
        // The rocker: one round key split across its middle, a triangle on each half; a held half
        // sinks and darkens.
        const SDL_Rect round=up->shape;
        const float cx=round.x+round.w*0.5f,split=float(dn->bounds.y),R=round.w*0.5f;
        collar(round);
        paintSilverKey(canvas,round,R,false,DeviceControlIcon::up,1,keys,false);
        for(int half=0;half<2;++half) {
            const bool held=down(half ? keyIdDown : keyIdUp);
            const float a=half ? split : float(round.y),b=half ? float(round.y+round.h) : split;
            if(held)canvas.paint(round.x,a,round.x+round.w,b,[&](float x,float y) {
                return canvas.edge(std::max(deviceRoundedDistance(round,R,x,y)+0.3f,std::max(a-y,y-b)));
            },[&](float,float,Rgb p) {return p*0.68f;});
            const float ty=half ? split+9.5f : split-9.5f,dir=half ? 1.f : -1.f,sink=held ? 0.7f : 0;
            const std::array<std::array<float,2>,3> t{{{cx-5.5f,ty-dir*2.6f+sink},{cx+5.5f,ty-dir*2.6f+sink},{cx,ty+dir*3.4f+sink}}};
            canvas.paint(cx-7,ty-6,cx+7,ty+7,[&](float x,float y) {return canvas.edge(polygon(x,y,t));},
                         [&](float,float,Rgb) {return held ? Rgb{54,56,62} : Rgb{70,72,80};});
        }
        canvas.paint(round.x,split-1.5f,round.x+round.w,split+1.5f,[&](float x,float y) {
            return canvas.edge(std::fabs(y-split)-0.45f)*canvas.edge(deviceRoundedDistance(round,R,x,y)+1.2f)*0.8f;
        },[](float,float,Rgb) {return Rgb{110,112,120};});
    }

    if(!view.keyboard)return;
    // The keyboard's tray, lighter than the body with a shaded rim, then its keys.
    const SDL_Rect tray{3,156,314,202};
    canvas.paint(tray.x-2,tray.y-2,tray.x+tray.w+2,tray.y+tray.h+2,[&](float x,float y) {
        return canvas.edge(std::fabs(deviceRoundedDistance(tray,12,x,y))-0.7f)*0.8f;
    },[](float,float,Rgb) {return Rgb{140,142,148};});
    canvas.paint(tray.x,tray.y,tray.x+tray.w,tray.y+tray.h,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(tray,12,x,y)+0.8f);
    },[&](float x,float y,Rgb) {return metal(x,y,1.04f-0.06f*clamp01((y-tray.y)/tray.h));});
    SilverKeyLook caps{Rgb{136,138,146},Rgb{250,250,252},Rgb{214,216,222},Rgb{10,10,12},Rgb{250,250,252},
                       Rgb{62,62,68},Rgb{62,62,68},0.8f,0.74f,0.3f};
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.section!=DeviceControlSection::keyboard)continue;
        const int index=b.key-keyIdKeyboard;
        if(index<0 || index>=nx70vKeyCount)continue;
        paintClieKeyCap(canvas,b.bounds,deviceButtonCorner(profile,b),down(b.key),nx70vLegends[index],caps,1,false,tg50Blue);
    }
}

// Windows Mobile iPAQs. The body fills the strip, darker at its edge, and its lower corners
// round off into the window background.
const Rgb ipaqBackground{18,19,22};
// The shade runs from top to bottom over span units, the body's height unless given.
// A round LED: green, red or amber (SoC::Attention colour bits) with a soft glow, dark grey when off. size
// scales it for strips with more units per pixel.
void paintLedLamp(Canvas& canvas, float lx, float ly, uint8_t colour, float size) {
    const bool green=colour&1,red=colour&2;
    const Rgb lamp=green && red ? Rgb{255,170,40} : green ? Rgb{80,232,110} : red ? Rgb{255,72,60} : Rgb{34,35,39};
    const float k=size;
    if(colour) canvas.paint(lx-8*k,ly-8*k,lx+8*k,ly+8*k,[&](float x,float y) {
        return clamp01(1-std::hypot(x-lx,y-ly)/(7*k))*0.4f;
    },[&](float,float,Rgb) {return lamp;});
    canvas.paint(lx-5*k,ly-5*k,lx+5*k,ly+5*k,[&](float x,float y) {return canvas.edge(std::hypot(x-lx,y-ly)-3.6f*k);},
                 [](float,float,Rgb) {return Rgb{12,12,14};});
    canvas.paint(lx-5*k,ly-5*k,lx+5*k,ly+5*k,[&](float x,float y) {return canvas.edge(std::hypot(x-lx,y-ly)-2.8f*k);},
                 [&](float x,float y,Rgb) {
        // A small highlight up and to the left.
        const float g=clamp01(1-std::hypot(x-lx+0.9f*k,y-ly+0.9f*k)/(1.6f*k));
        return lamp+Rgb{60,60,60}*(g*g);
    });
}

void paintIpaqBody(Canvas& canvas, float width, float H, float corner, Rgb top, Rgb bottom, float grain, float span=0) {
    if(span<=0)span=H;
    const SDL_Rect body{0,-int(corner)-2,int(width),int(H+corner)+2};
    canvas.paint(0,0,width,H,[](float,float) {return 1.f;},[](float,float,Rgb) {return ipaqBackground;});
    auto d=[&](float x,float y) {return deviceRoundedDistance(body,corner,x,y);};
    canvas.paint(0,0,width,H,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
        Rgb c=mix(top,bottom,std::pow(clamp01(y/span),1.2f))+Rgb{grain,grain,grain}*speckle(x,y);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        // The body curves away towards its outline.
        return c*(1-0.12f*t*t)*(1-0.3f*clamp01(1+d(x,y)/5));
    });
}

// A round dark key in a raised metal ring, hit by its whole ring: the ring lit from above, a
// dark groove, a glossy dome with a soft highlight and a light icon. Held keys sink and darken.
void paintIpaqRoundKey(Canvas& canvas, const SDL_Rect& hit, bool held, DeviceControlIcon icon, float iconScale) {
    const float cx=hit.x+hit.w*0.5f,cy=hit.y+hit.h*0.5f,R=hit.w*0.5f,dome=R*0.78f,sink=held ? 0.8f : 0;
    const float x0=hit.x-4,y0=hit.y-4,x1=hit.x+hit.w+4,y1=hit.y+hit.h+5;
    auto dr=[&](float x,float y) {return std::hypot(x-cx,y-cy)-R;};
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return clamp01((2-dr(x,y-1.6f))/4)*0.35f;},
                 [](float,float,Rgb) {return Rgb{0,0,0};});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dr(x,y));},[&](float x,float y,Rgb) {
        // Bright metal falling off to the lower half, with a lit lip at the very bottom.
        const float t=clamp01((y-hit.y)/hit.h);
        Rgb c=mix(Rgb{248,249,252},Rgb{128,132,140},std::pow(t,0.8f));
        return mix(c,Rgb{214,218,226},clamp01((t-0.86f)*7)*clamp01(1+dr(x,y)/1.5f));
    });
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy)-dome-1.4f);},
                 [](float,float,Rgb) {return Rgb{22,23,27};});
    auto dk=[&](float x,float y) {return std::hypot(x-cx,y-cy-sink)-dome;};
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dk(x,y));},[&](float x,float y,Rgb) {
        const float r=std::hypot((x-cx+dome*0.15f)/dome,(y-cy-sink+dome*0.35f)/(dome*0.8f));
        Rgb c=Rgb{38,40,46}+Rgb{40,42,48}*std::pow(clamp01(1-r),1.6f);
        c=mix(Rgb{16,17,20},c,clamp01(-dk(x,y)/3));
        return held ? c*(0.5f+0.15f*clamp01(-dk(x,y-1.6f)/3)) : c;
    });
    // A fine highlight round the top of the dome.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(dk(x,y)+1)-0.4f)*(held ? 0.1f : 0.5f)*clamp01((cy-y)/dome);
    },[](float,float,Rgb) {return Rgb{128,132,142};});
    const Rgb ink=held ? Rgb{96,99,106} : Rgb{206,209,216};
    const float k=iconScale,reach=11*k,icy=cy+sink;
    canvas.paint(cx-reach,icy-reach,cx+reach,icy+reach,[&](float x,float y) {
        return canvas.edge(iconDistance(icon,(x-cx)/k,(y-icy)/k)*k-0.6f*k);
    },[&](float,float,Rgb) {return ink;});
}

// rx1950 five-way: a near-square mirror chrome pad in a thin silver ring, four small ticks and a
// dark glossy centre key.
void paintIpaqChromeNavigator(Canvas& canvas, const DeviceControlProfile& profile, int ox, DeviceKeyMask pressed) {
    SDL_Rect n=profile.navigator,sel=profile.select;n.x+=ox;sel.x+=ox;
    const float corner=profile.navigatorCorner,ring=4,cx=n.x+n.w*0.5f,cy=n.y+n.h*0.5f;
    const SDL_Rect pad{n.x+int(ring),n.y+int(ring),n.w-2*int(ring),n.h-2*int(ring)};
    auto dn=[&](float x,float y) {return deviceRoundedDistance(n,corner,x,y);};
    auto dp=[&](float x,float y) {return deviceRoundedDistance(pad,corner-ring,x,y);};
    const float x0=n.x-4,y0=n.y-3,x1=n.x+n.w+4,y1=n.y+n.h+6;
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return clamp01((2.5f-dn(x,y-2))/5)*0.5f;},
                 [](float,float,Rgb) {return Rgb{0,0,0};});
    // A thin satin silver ring with a dark seam inside it.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dn(x,y));},[&](float,float y,Rgb) {
        return mix(Rgb{236,238,242},Rgb{150,154,162},clamp01((y-n.y)/n.h));
    });
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dp(x,y)-1);},[](float,float,Rgb) {return Rgb{40,42,48};});
    // Mirror chrome: a bright band along the top, dark reflections across the middle and a lit
    // lower lip, a little darker towards the sides, dished towards the centre key.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(dp(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-pad.y)/pad.h),side=std::fabs(x-cx)/(pad.w*0.5f);
        Rgb c=t<0.22f ? mix(Rgb{240,242,246},Rgb{74,77,86},t/0.22f)
            : t<0.55f ? mix(Rgb{74,77,86},Rgb{128,132,142},(t-0.22f)/0.33f)
            : t<0.85f ? mix(Rgb{128,132,142},Rgb{64,66,74},(t-0.55f)/0.3f)
                      : mix(Rgb{64,66,74},Rgb{214,217,224},(t-0.85f)/0.15f);
        c=c*(1-0.25f*side*side);
        // A bright rolled edge just inside the seam.
        c=mix(c,Rgb{248,249,252},canvas.edge(std::fabs(dp(x,y)+1.5f)-0.6f)*0.6f*(t<0.5f ? 1.f : 0.5f));
        return c*(1-0.5f*navigatorHeld(n,x,y,pressed));
    });
    // Small tick marks halfway out from the centre key, one per direction.
    const float ax=(sel.w*0.5f+pad.w*0.5f)*0.5f+2,ay=(sel.h*0.5f+pad.h*0.5f)*0.5f+2;
    for(auto [dx,dy]:{std::pair<float,float>{0,-1},{0,1},{-1,0},{1,0}}) {
        const float tx=cx+dx*ax,ty=cy+dy*ay;
        canvas.paint(tx-6,ty-6,tx+6,ty+6,[&](float x,float y) {
            return canvas.edge(segment(x,y,tx-dx*3.5f,ty-dy*3.5f,tx+dx*3.5f,ty+dy*3.5f)-0.7f)*0.85f;
        },[](float,float,Rgb) {return Rgb{30,31,36};});
    }
    // The centre key: dark glossy, in a bright groove, with a soft highlight high on its face.
    const bool held=(pressed&deviceKeyBit(keyIdSelect))!=0;
    const float sc=profile.selectCorner,sink=held ? 1.f : 0;
    auto ds=[&](float x,float y) {return deviceRoundedDistance(sel,sc,x,y);};
    canvas.paint(sel.x-4,sel.y-4,sel.x+sel.w+4,sel.y+sel.h+5,[&](float x,float y) {return canvas.edge(ds(x,y)-2.2f);},
                 [&](float,float y,Rgb) {return mix(Rgb{236,238,242},Rgb{120,124,132},clamp01((y-sel.y)/sel.h));});
    canvas.paint(sel.x-4,sel.y-4,sel.x+sel.w+4,sel.y+sel.h+5,[&](float x,float y) {return canvas.edge(ds(x,y-sink));},
                 [&](float x,float y,Rgb) {
        const float t=clamp01((y-sel.y-sink)/sel.h);
        Rgb c=mix(Rgb{28,29,34},Rgb{70,73,80},t);
        const float r=std::hypot((x-sel.x-sel.w*0.5f)/(sel.w*0.34f),(y-sel.y-sink-sel.h*0.28f)/(sel.h*0.16f));
        c=mix(c,Rgb{236,238,244},clamp01(1-r)*0.8f);
        return held ? c*0.45f : c;
    });
}

// iPAQ rx1950: satin silver, round dark keys in bright rings close round a chrome five-way.
// The charge LED sits above the Wireless key, where the front's top right corner would be.
void paintRx1950Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                         DeviceStick stick) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    paintIpaqBody(canvas,width,H,44,Rgb{208,211,217},Rgb{150,154,162},6);
    // The lower edge of the screen's bezel.
    canvas.paint(0,0,width,6,[&](float,float y) {return canvas.edge(y-1.6f);},[](float,float,Rgb) {return Rgb{70,73,80};});
    canvas.paint(0,0,width,8,[&](float,float y) {return canvas.edge(std::fabs(y-3.2f)-1.2f)*0.8f;},
                 [](float,float,Rgb) {return Rgb{244,246,250};});
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(deviceNavigatorButton(profile,b))continue;
        SDL_Rect r=b.bounds;r.x+=ox;
        paintIpaqRoundKey(canvas,r,down(b.key),b.icon,1.35f);
    }
    paintIpaqChromeNavigator(canvas,profile,ox,pressed);
    if(stick.lampShown) paintLedLamp(canvas,float(ox+438),26,stick.lamp,2);
}

// What's printed on each h4350 keyboard key, in h4350Key order: the black face, the blue
// function character at its upper left, and a drawn mark.
enum class H4350Mark { none, del, enter, up, down, left, right, fn, start, today, accents };
struct H4350Legend { const char* face; const char* blue; H4350Mark mark; };
const H4350Legend h4350Legends[39]={
    {"Q","",H4350Mark::none},{"W","@",H4350Mark::none},{"E","$",H4350Mark::none},{"R","%",H4350Mark::none},
    {"T","~",H4350Mark::none},{"Y","-",H4350Mark::none},{"U","1",H4350Mark::none},{"I","2",H4350Mark::none},
    {"O","3",H4350Mark::none},{"P","/",H4350Mark::none},
    {"A","(",H4350Mark::none},{"S",")",H4350Mark::none},{"D",":",H4350Mark::none},{"F","=",H4350Mark::none},
    {"G","",H4350Mark::up},{"H","+",H4350Mark::none},{"J","4",H4350Mark::none},{"K","5",H4350Mark::none},
    {"L","6",H4350Mark::none},{"","Del",H4350Mark::del},
    {"Shift","Lock",H4350Mark::none},{"Z","&",H4350Mark::none},{"X",";",H4350Mark::none},{"C","",H4350Mark::left},
    {"V","",H4350Mark::down},{"B","",H4350Mark::right},{"N","7",H4350Mark::none},{"M","8",H4350Mark::none},
    {"!","9",H4350Mark::none},{"","OK",H4350Mark::enter},
    {"","",H4350Mark::fn},{"Tab","",H4350Mark::none},{"","",H4350Mark::start},{"","",H4350Mark::today},
    {"","",H4350Mark::accents},{".","*",H4350Mark::none},{",","0",H4350Mark::none},{"?","#",H4350Mark::none},
    {"'","\"",H4350Mark::none}};

// iPAQ h4350: bluish silver above, the round keys and chrome five-way in a recessed blue chrome
// band, then a slate blue-grey panel whose top edge sags in the middle like the key rows, with
// pale silver domed keys, black legends and blue function characters. The body tapers a little
// to big rounded lower corners. Hidden, the row ends in the panel's rounded corners. Everything
// above the row's lower 32 units is drawn the same either way.
void paintH4350Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                        const DeviceControlView& view) {
    const float H=view.keyboard ? profile.height : profile.height-profile.keyboardHeight;
    const float W=width,row=profile.height-profile.keyboardHeight;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    // Body outline: straight sides down the row, then a slight taper and wide lower corners.
    const float corner=view.keyboard ? 40 : 30;
    auto body=[&](float x,float y) {
        const float inset=view.keyboard ? 5*clamp01((y-row)/(H-row)) : 0;
        const SDL_Rect r{0,-int(corner)-2,int(W),int(H+corner)+2};
        return deviceRoundedDistance(r,corner,W*0.5f+std::fabs(x-W*0.5f)+inset,y);
    };
    canvas.paint(0,0,W,H,[](float,float) {return 1.f;},[](float,float,Rgb) {return ipaqBackground;});
    canvas.paint(0,0,W,H,[&](float x,float y) {return canvas.edge(body(x,y));},[&](float x,float y,Rgb) {
        Rgb c=mix(Rgb{204,213,230},Rgb{170,180,202},std::pow(clamp01(y/row),1.2f))+Rgb{5,5,5}*speckle(x,y);
        const float t=std::fabs(x-W*0.5f)/(W*0.5f);
        return c*(1-0.1f*t*t)*(1-0.3f*clamp01(1+body(x,y)/5));
    });
    // The lower edge of the screen's bezel.
    canvas.paint(0,0,W,6,[&](float,float y) {return canvas.edge(y-1.6f);},[](float,float,Rgb) {return Rgb{64,68,78};});
    canvas.paint(0,0,W,8,[&](float,float y) {return canvas.edge(std::fabs(y-3.2f)-1.2f)*0.8f;},
                 [](float,float,Rgb) {return Rgb{242,245,250};});

    // The recessed band: blue chrome with a bright reflection near its top, its sides closing in.
    const float bandTop=22;
    auto band=[&](float x,float y) {
        const float inset=20+8*clamp01((y-bandTop)/70);
        const SDL_Rect r{0,int(bandTop),int(W),int(H)};
        return deviceRoundedDistance(r,16,W*0.5f+std::fabs(x-W*0.5f)+inset,y);
    };
    const float bandBottom=std::min(H,110.f);
    canvas.paint(0,bandTop-3,W,bandBottom,[&](float x,float y) {
        return canvas.edge(std::fabs(band(x,y)-0.8f)-0.8f)*0.7f*canvas.edge(body(x,y));
    },[](float,float,Rgb) {return Rgb{84,94,116};});
    canvas.paint(0,bandTop-3,W,bandBottom,[&](float x,float y) {return canvas.edge(band(x,y))*canvas.edge(body(x,y));},
                 [&](float x,float y,Rgb) {
        const float t=clamp01((y-bandTop)/60);
        Rgb c=mix(Rgb{104,138,186},Rgb{50,78,122},t);
        c=c+Rgb{70,74,70}*std::exp(-std::pow((y-bandTop-8)/3.5f,2.f));
        // Shadow under the band's top lip.
        c=c*(1-0.4f*clamp01(1+band(x,y)/3)*clamp01((bandTop+6-y)/6));
        return c+Rgb{4,4,5}*speckle(x,y);
    });

    // The slate keyboard panel, its top edge sagging between the outer keys.
    auto panelTop=[&](float x) {const float u=(x-W*0.5f)/(W*0.5f);return 66+22*(1-u*u);};
    canvas.paint(0,60,W,H,[&](float x,float y) {return canvas.edge(panelTop(x)-y)*canvas.edge(body(x,y));},
                 [&](float x,float y,Rgb) {
        Rgb c=mix(Rgb{104,112,128},Rgb{80,87,102},clamp01((y-60)/264))+Rgb{4,4,5}*speckle(x,y);
        // A lit rounded edge along the top, the body darkening towards its outline.
        c=mix(c,Rgb{150,158,176},clamp01(1-(y-panelTop(x))/2.5f)*0.7f);
        return c*(1-0.3f*clamp01(1+body(x,y)/5));
    });
    canvas.paint(0,60,W,H,[&](float x,float y) {return canvas.edge(std::fabs(y-panelTop(x)+1.2f)-0.6f)*0.6f;},
                 [](float,float,Rgb) {return Rgb{24,30,44};});

    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.section!=DeviceControlSection::main || deviceNavigatorButton(profile,b))continue;
        SDL_Rect r=b.bounds;r.x+=ox;
        paintIpaqRoundKey(canvas,r,down(b.key),b.icon,1.f);
    }
    // The five-way sits in a dark rounded-square surround.
    {
        SDL_Rect s=profile.navigator;s.x+=ox-5;s.y-=5;s.w+=10;s.h+=10;
        const float sc=profile.navigatorCorner+5;
        auto ds=[&](float x,float y) {return deviceRoundedDistance(s,sc,x,y);};
        canvas.paint(s.x-3,s.y-3,s.x+s.w+3,s.y+s.h+5,[&](float x,float y) {return clamp01((2-ds(x,y-1.6f))/4)*0.35f;},
                     [](float,float,Rgb) {return Rgb{0,0,0};});
        canvas.paint(s.x-3,s.y-3,s.x+s.w+3,s.y+s.h+5,[&](float x,float y) {return canvas.edge(ds(x,y));},
                     [&](float,float y,Rgb) {return mix(Rgb{40,44,54},Rgb{14,15,19},clamp01((y-s.y)/s.h));});
        canvas.paint(s.x-3,s.y-3,s.x+s.w+3,s.y+s.h+5,[&](float x,float y) {
            return canvas.edge(std::fabs(ds(x,y)+0.7f)-0.35f)*0.5f*clamp01((s.y+s.h*0.5f-y)/(s.h*0.5f));
        },[](float,float,Rgb) {return Rgb{140,150,170};});
    }
    // Chrome that mirrors the blue band: a bright rim, a blue dish and a pale select key.
    paintNavigator(canvas,profile,ox,pressed,{Rgb{16,18,24},Rgb{228,236,248},Rgb{96,110,136},Rgb{92,122,170},
                                              Rgb{44,62,98},Rgb{255,255,255},9,0.45f,0.35f,0.6f,
                                              Rgb{14,16,22},Rgb{214,226,244},Rgb{84,104,140},Rgb{255,255,255}});
    if(!view.keyboard)return;

    const SilverKeyLook keys{Rgb{40,44,54},Rgb{242,245,250},Rgb{168,176,192},Rgb{14,14,16},Rgb{132,140,158},
                             Rgb{22,24,30},Rgb{22,24,30},1.3f,0.66f};
    const Rgb blue{26,104,196};
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        const int index=b.key-keyIdKeyboard;
        if(b.section!=DeviceControlSection::keyboard || index<0 || index>=39)continue;
        SDL_Rect r=b.bounds;r.x+=ox;
        const bool held=down(b.key);
        const float kc=deviceButtonCorner(profile,b);
        // A soft shadow on the panel below each dome.
        auto dk=[&](float x,float y) {return deviceRoundedDistance(r,kc,x,y);};
        canvas.paint(r.x-4,r.y-2,r.x+r.w+4,r.y+r.h+6,[&](float x,float y) {return clamp01((3-dk(x,y-2.2f))/5)*0.4f;},
                     [](float,float,Rgb) {return Rgb{0,0,0};});
        paintSilverKey(canvas,r,kc,held,b.icon,1,keys,false);
        const float sink=held ? 0.7f : 0,cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f+sink;
        const Rgb ink=held ? Rgb{58,60,66} : Rgb{22,24,30};
        const Rgb fn=held ? blue*0.6f : blue;
        const auto& legend=h4350Legends[index];
        auto text=[&](const char* s,float gx,float gy,float size,float weight,Rgb colour) {
            const float hw=tg50TextWidth(s,size)*0.5f+2,ty=gy-3*size;
            canvas.paint(gx-hw,ty-2*size-1,gx+hw,ty+8*size+1,[&](float x,float y) {
                return canvas.edge(tg50TextDistance(s,x-gx,y-ty,size)-weight);
            },[&](float,float,Rgb) {return colour;});
        };
        auto mark=[&](float gx,float gy,float reach,Rgb colour,auto distance) {
            canvas.paint(gx-reach,gy-reach,gx+reach,gy+reach,[&](float x,float y) {
                return canvas.edge(distance(x-gx,y-gy));
            },[&](float,float,Rgb) {return colour;});
        };
        const bool word=std::strlen(legend.face)>1,small=*legend.blue!=0 || (legend.mark>=H4350Mark::up && legend.mark<=H4350Mark::right);
        if(word && *legend.blue) {
            // Shift, with Lock above it in blue.
            text(legend.blue,cx,cy-5.5f,0.72f,0.42f,fn);
            text(legend.face,cx,cy+4.5f,0.85f,0.5f,ink);
        } else if(word) {
            text(legend.face,cx,cy,0.95f,0.55f,ink);
        } else if(*legend.face) {
            text(legend.face,small ? cx+2.5f : cx,small ? cy+1.5f : cy,1.55f,0.8f,ink);
            if(*legend.blue)text(legend.blue,cx-7.5f,cy-7,0.85f,0.5f,fn);
        }
        switch(legend.mark) {
            case H4350Mark::del: case H4350Mark::enter: {
                // The blue word above, a black arrow under it: left for Del, a return for OK.
                text(legend.blue,cx,cy-5.5f,0.85f,0.5f,fn);
                const bool enter=legend.mark==H4350Mark::enter;
                mark(cx,cy+4.5f,10,ink,[&](float u,float v) {
                    float d=enter ? std::min(segment(u,v,6,-4,6,1),segment(u,v,6,1,-6,1)) : segment(u,v,-6,0,6,0);
                    const float hx=-6,hy=enter ? 1.f : 0.f;
                    d=std::min({d,segment(u,v,hx,hy,hx+3,hy-2.6f),segment(u,v,hx,hy,hx+3,hy+2.6f)});
                    return d-0.75f;
                });
                break;
            }
            case H4350Mark::up: case H4350Mark::down: case H4350Mark::left: case H4350Mark::right: {
                // A small blue triangle where the function character goes.
                const float a=legend.mark==H4350Mark::up ? -1.5708f : legend.mark==H4350Mark::down ? 1.5708f
                             : legend.mark==H4350Mark::left ? 3.14159f : 0.f;
                const float ca=std::cos(a),sa=std::sin(a);
                mark(cx-7.5f,cy-6.5f,6,fn,[&](float u,float v) {
                    const float px=u*ca+v*sa,py=-u*sa+v*ca;
                    return std::max({-px-2.2f,px*0.5f+std::fabs(py)*0.87f-1.8f})-0.2f;
                });
                break;
            }
            case H4350Mark::fn:
                mark(cx,cy,9,fn,[&](float u,float v) {return std::hypot(u,v)-5.8f;});
                break;
            case H4350Mark::start: case H4350Mark::today: {
                const auto icon=legend.mark==H4350Mark::start ? DeviceControlIcon::start : DeviceControlIcon::today;
                const float k=0.78f;
                mark(cx,cy,11,ink,[&](float u,float v) {return iconDistance(icon,u/k,v/k)*k-0.6f;});
                break;
            }
            case H4350Mark::accents: {
                // The accent key's a-acute and u-diaeresis in blue at the left of the space bar.
                const float gx=r.x+16,gy=cy+1;
                text("au",gx,gy,1.1f,0.6f,fn);
                mark(gx,gy,12,fn,[&](float u,float v) {
                    return std::min({segment(u,v,-3.8f,-3.6f,-2.2f,-5.6f),std::hypot(u-1.9f,v+4.4f)-0.8f,
                                     std::hypot(u-4.5f,v+4.4f)-0.8f})-0.4f;
                });
                break;
            }
            default: break;
        }
    }
}

// What's printed on each Treo 650 keyboard key, in treoKey order: the face, the Alt character at
// its upper right, a drawn mark and whether the key is one of the dark number keys.
enum class TreoMark { none, sun, backspace, enter, shiftFind, shift };
struct TreoLegend { const char* face; const char* alt; TreoMark mark; bool dark; };
const TreoLegend treo650Legends[35]={
    {"Q","/",TreoMark::none,false},{"W","+",TreoMark::none,false},{"E","1",TreoMark::none,true},
    {"R","2",TreoMark::none,true},{"T","3",TreoMark::none,true},{"Y","(",TreoMark::none,false},
    {"U",")",TreoMark::none,false},{"I","@",TreoMark::none,false},{"O","\"",TreoMark::none,false},
    {"P","",TreoMark::sun,false},
    {"A","&",TreoMark::none,false},{"S","-",TreoMark::none,false},{"D","4",TreoMark::none,true},
    {"F","5",TreoMark::none,true},{"G","6",TreoMark::none,true},{"H","$",TreoMark::none,false},
    {"J","!",TreoMark::none,false},{"K",":",TreoMark::none,false},{"L","'",TreoMark::none,false},
    {"","",TreoMark::backspace,false},
    {"","",TreoMark::none,true},{"Z","*",TreoMark::none,false},{"X","7",TreoMark::none,true},
    {"C","8",TreoMark::none,true},{"V","9",TreoMark::none,true},{"B","#",TreoMark::none,false},
    {"N","?",TreoMark::none,false},{"M",",",TreoMark::none,false},{".","",TreoMark::none,false},
    {"","",TreoMark::enter,false},
    {"","",TreoMark::shiftFind,false},{"0","",TreoMark::none,true},{"","",TreoMark::none,false},
    {"Alt","",TreoMark::none,false},{"","",TreoMark::shift,false},
};

// Treo 650: silver-grey metal, the light screen surround, then a chrome band whose lower edge
// dips under the five-way, holding silver keys with navy icons (the Phone handset green, End
// red). Below it the keyboard: pearl letter keys with black legends and navy number keys with
// white ones, each Alt character small at its upper right. Hidden, the strip ends under the band.
void paintTreo650Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed,
                          const DeviceControlView& view) {
    const float H=view.keyboard ? profile.height : profile.height-profile.keyboardHeight;
    const float W=width;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    // Body with rounded lower corners under the keyboard.
    const float corner=view.keyboard ? 34 : 14;
    auto body=[&](float x,float y) {
        const SDL_Rect r{0,-int(corner)-2,int(W),int(H+corner)+2};
        return deviceRoundedDistance(r,corner,x,y);
    };
    canvas.paint(0,0,W,H,[](float,float) {return 1.f;},[](float,float,Rgb) {return Rgb{18,19,22};});
    canvas.paint(0,0,W,H,[&](float x,float y) {return canvas.edge(body(x,y));},[&](float x,float y,Rgb) {
        Rgb c=mix(Rgb{156,162,170},Rgb{112,118,128},clamp01(y/profile.height));
        c=c+Rgb{2.5f,2.5f,2.5f}*std::sin(y*7.9f+std::sin(x*0.27f)*0.8f);
        const float t=std::fabs(x-W*0.5f)/(W*0.5f);
        return c*(1-0.14f*t*t)*(1-0.3f*clamp01(1+body(x,y)/5));
    });
    // The light grey screen surround, its edge against the screen and its rounded lower lip.
    const float cx=W*0.5f;
    auto surroundBottom=[&](float x) {const float u=(x-cx)/(W*0.5f);return 22-6*u*u;};
    canvas.paint(0,0,W,24,[&](float x,float y) {return canvas.edge(y-surroundBottom(x));},[&](float x,float y,Rgb) {
        return mix(Rgb{214,217,220},Rgb{184,188,193},clamp01(y/22))+Rgb{3,3,3}*speckle(x,y);
    });
    canvas.paint(0,0,W,3,[&](float,float y) {return canvas.edge(y-1.4f);},[](float,float,Rgb) {return Rgb{40,42,46};});
    // Chrome band: bright along its top, a dark reflection across the middle, lit again below.
    auto bandBottom=[&](float x) {return 93+12*std::exp(-std::pow((x-cx)/64,2.f));};
    auto band=[&](float x,float y) {return std::max(surroundBottom(x)-y,y-bandBottom(x));};
    const float bandEnd=std::min(H,110.f);
    canvas.paint(0,10,W,bandEnd,[&](float x,float y) {return canvas.edge(band(x,y))*canvas.edge(body(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-surroundBottom(x))/(bandBottom(x)-surroundBottom(x)));
        Rgb c=mix(Rgb{236,239,243},Rgb{150,156,166},t);
        c=c*(1-0.38f*std::exp(-std::pow((t-0.52f)/0.13f,2.f)));
        c=c+Rgb{24,24,26}*std::exp(-std::pow((t-0.86f)/0.07f,2.f));
        return c+Rgb{3,3,3}*std::sin(x*0.9f+y*0.2f);
    });
    // Dark seams above and below the band.
    canvas.paint(0,10,W,bandEnd,[&](float x,float y) {
        return std::max(canvas.edge(std::fabs(y-surroundBottom(x))-0.5f)*0.7f,canvas.edge(std::fabs(y-bandBottom(x))-0.6f)*0.8f);
    },[](float,float,Rgb) {return Rgb{56,60,68};});

    const SilverKeyLook silver{Rgb{70,74,84},Rgb{246,248,251},Rgb{176,182,192},Rgb{14,14,16},Rgb{250,251,253},
                               Rgb{40,50,84},Rgb{36,42,66},1.3f,0.7f,0.12f};
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.section!=DeviceControlSection::main || deviceNavigatorButton(profile,b))continue;
        const SDL_Rect r=shifted(b.bounds);
        const bool held=down(b.key);
        auto dk=[&](float x,float y) {return deviceRoundedDistance(r,deviceButtonCorner(profile,b),x,y);};
        canvas.paint(r.x-4,r.y-2,r.x+r.w+4,r.y+r.h+6,[&](float x,float y) {return clamp01((3-dk(x,y-2.2f))/5)*0.35f;},
                     [](float,float,Rgb) {return Rgb{0,0,0};});
        paintSilverKey(canvas,r,deviceButtonCorner(profile,b),held,b.icon,1,silver,false);
        const Rgb ink=b.key==keyIdHard1 ? Rgb{36,150,64} : b.key==keyIdPower ? Rgb{206,36,36} : silver.ink;
        const float k=r.h<24 ? 0.8f : 1.05f,kcx=r.x+r.w*0.5f,kcy=r.y+r.h*0.5f+(held ? 0.7f : 0);
        canvas.paint(kcx-11*k,kcy-11*k,kcx+11*k,kcy+11*k,[&](float x,float y) {
            const float w=b.icon==DeviceControlIcon::phone || b.icon==DeviceControlIcon::phoneEnd ? 0.9f : 0.6f;
            return canvas.edge(iconDistance(b.icon,(x-kcx)/k,(y-kcy)/k)*k-w*k);
        },[&](float,float,Rgb) {return held ? ink*0.7f : ink;});
    }
    // Five-way: a silver ring with printed navy arrows round a chrome oval select key.
    paintNavigator(canvas,profile,ox,pressed,{Rgb{60,64,74},Rgb{250,251,253},Rgb{170,176,188},Rgb{208,212,220},
                                              Rgb{168,174,184},Rgb{255,255,255},7,0.4f,0.25f,0.7f,
                                              Rgb{40,44,54},Rgb{226,230,236},Rgb{110,116,128},Rgb{255,255,255}});
    {
        SDL_Rect n=profile.navigator;n.x+=ox;
        const float ncx=n.x+n.w*0.5f,ncy=n.y+n.h*0.5f;
        const struct {float x,y,a;} arrows[]={{ncx,n.y+7.f,-1.5708f},{ncx,n.y+n.h-7.f,1.5708f},
                                               {n.x+8.f,ncy,3.14159f},{n.x+n.w-8.f,ncy,0}};
        const KeyId keys[]={keyIdUp,keyIdDown,keyIdLeft,keyIdRight};
        for(int i=0;i<4;++i) {
            const auto& a=arrows[i];
            const float ca=std::cos(a.a),sa=std::sin(a.a);
            const Rgb ink=down(keys[i]) ? Rgb{30,40,80} : Rgb{40,56,120};
            canvas.paint(a.x-5,a.y-5,a.x+5,a.y+5,[&](float x,float y) {
                const float px=(x-a.x)*ca+(y-a.y)*sa,py=-(x-a.x)*sa+(y-a.y)*ca;
                return canvas.edge(std::max(-px-1.8f,px*0.5f+std::fabs(py)*0.87f-1.4f)-0.1f);
            },[&](float,float,Rgb) {return ink;});
        }
    }
    if(!view.keyboard)return;

    const SilverKeyLook pearl{Rgb{58,62,70},Rgb{248,246,240},Rgb{204,202,196},Rgb{10,10,10},Rgb{176,182,192},
                              Rgb{20,22,28},Rgb{20,22,28},1.1f,0.72f,0.14f};
    const SilverKeyLook navy{Rgb{30,34,44},Rgb{62,78,112},Rgb{22,30,52},Rgb{26,30,40},Rgb{150,158,172},
                             Rgb{236,240,246},Rgb{236,240,246},1.1f,0.65f,0.14f};
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        const int index=b.key-keyIdKeyboard;
        if(b.section!=DeviceControlSection::keyboard || index<0 || index>=35)continue;
        const auto& legend=treo650Legends[index];
        const auto& look=legend.dark ? navy : pearl;
        const SDL_Rect r=shifted(b.bounds);
        const bool held=down(b.key);
        const float kc=deviceButtonCorner(profile,b);
        auto dk=[&](float x,float y) {return deviceRoundedDistance(r,kc,x,y);};
        canvas.paint(r.x-4,r.y-2,r.x+r.w+4,r.y+r.h+6,[&](float x,float y) {return clamp01((3-dk(x,y-2.2f))/5)*0.45f;},
                     [](float,float,Rgb) {return Rgb{0,0,0};});
        paintSilverKey(canvas,r,kc,held,b.icon,1,look,false);
        const float sink=held ? 0.7f : 0,kx=r.x+r.w*0.5f,ky=r.y+r.h*0.5f+sink;
        const Rgb ink=held ? look.ink*0.8f+look.faceBottom*0.2f : look.ink;
        auto text=[&](const char* t,float gx,float gy,float size,float weight) {
            const float hw=tg50TextWidth(t,size)*0.5f+2,ty=gy-3*size;
            canvas.paint(gx-hw,ty-2*size-1,gx+hw,ty+8*size+1,[&](float x,float y) {
                return canvas.edge(tg50TextDistance(t,x-gx,y-ty,size)-weight);
            },[&](float,float,Rgb) {return ink;});
        };
        auto mark=[&](float gx,float gy,float reach,auto distance) {
            canvas.paint(gx-reach,gy-reach,gx+reach,gy+reach,[&](float x,float y) {
                return canvas.edge(distance(x-gx,y-gy));
            },[&](float,float,Rgb) {return ink;});
        };
        // An outlined up arrow, for Shift.
        auto upArrow=[&](float u,float v) {
            const std::array<std::array<float,2>,7> a{{{0,-5},{4.6f,-0.4f},{1.8f,-0.4f},{1.8f,4},{-1.8f,4},{-1.8f,-0.4f},{-4.6f,-0.4f}}};
            return std::fabs(polygon(u,v,a))-0.55f;
        };
        const bool word=std::strlen(legend.face)>1;
        if(word)text(legend.face,kx,ky+0.5f,1.05f,0.6f);
        else if(!std::strcmp(legend.face,"."))mark(kx,ky+4,3,[](float u,float v) {return std::hypot(u,v)-1.6f;});
        else if(*legend.face)text(legend.face,*legend.alt || legend.mark==TreoMark::sun ? kx-2.5f : kx,ky+1.5f,1.55f,0.8f);
        if(*legend.alt)text(legend.alt,kx+7,ky-6.5f,0.85f,0.5f);
        switch(legend.mark) {
            case TreoMark::sun:
                mark(kx+7,ky-7,6,[&](float u,float v) {
                    float d=ring(u,v,0,0,1.6f)-0.45f;
                    for(int n=0;n<8;++n) {
                        const float c=std::cos(degrees(45*n)),sn=std::sin(degrees(45*n));
                        d=std::min(d,segment(u,v,2.8f*c,2.8f*sn,4.2f*c,4.2f*sn)-0.4f);
                    }
                    return d;
                });
                break;
            case TreoMark::backspace:
                mark(kx,ky,10,[&](float u,float v) {
                    return std::min({segment(u,v,-6,0,6,0),segment(u,v,-6,0,-2.6f,-3),segment(u,v,-6,0,-2.6f,3)})-0.9f;
                });
                break;
            case TreoMark::enter:
                mark(kx,ky,10,[&](float u,float v) {
                    return std::min({segment(u,v,5,-5,5,2),segment(u,v,5,2,-5,2),segment(u,v,-5,2,-2,-1),segment(u,v,-5,2,-2,5)})-0.9f;
                });
                break;
            case TreoMark::shift:
                mark(kx,ky,8,upArrow);
                break;
            case TreoMark::shiftFind:
                // Shift's arrow, and Find's magnifier beside it.
                mark(kx-7,ky,8,upArrow);
                mark(kx+7,ky,8,[&](float u,float v) {
                    return std::min(ring(u,v,1.2f,-1.2f,3.2f)-0.6f,segment(u,v,-1.2f,1.2f,-4.6f,4.6f)-0.9f);
                });
                break;
            default: break;
        }
    }
}

// Zire 31: metallic blue body with a raised panel holding the keys, dark blue-grey app keys with
// light icons, a black five-way and a small power key with a green light above it.
void paintZire31Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto all=[&](float,float) {return 1.f;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    const Rgb body{78,100,140};
    canvas.paint(0,0,width,H,all,[&](float x,float y,Rgb) {
        Rgb c=mix(body*1.08f,body*0.74f,std::pow(y/H,1.1f));
        c=c+Rgb{3,3,4}*std::sin(y*7.9f+std::sin(x*0.27f)*0.8f);
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.22f*t*t);
    });
    // Lower edge of the silkscreen bezel.
    canvas.paint(0,0,width,4,[&](float,float y) {return canvas.edge(y-1.4f);},[](float,float,Rgb) {return Rgb{20,24,34};});
    canvas.paint(0,0,width,6,[&](float,float y) {return canvas.edge(std::fabs(y-2.8f)-0.8f)*0.7f;},
                 [](float,float,Rgb) {return Rgb{170,190,220};});
    // The raised panel round the keys: a shadow, a lighter top edge and a gently lit face.
    const SDL_Rect panel=shifted({19,6,286,100});
    auto dpanel=[&](float x,float y) {return deviceRoundedDistance(panel,42,x,y);};
    canvas.paint(panel.x-4,panel.y-2,panel.x+panel.w+4,panel.y+panel.h+6,[&](float x,float y) {
        return canvas.edge(dpanel(x,y-2.5f)-1)*0.5f;
    },[](float,float,Rgb) {return Rgb{22,28,42};});
    canvas.paint(panel.x-1,panel.y-1,panel.x+panel.w+1,panel.y+panel.h+1,[&](float x,float y) {return canvas.edge(dpanel(x,y));},
                 [&](float x,float y,Rgb) {
        Rgb c=mix(body*1.18f,body*0.86f,clamp01((y-panel.y)/panel.h));
        c=mix(c*1.15f,c,clamp01(-dpanel(x,y)/4));
        return c+Rgb{3,3,4}*std::sin(y*7.9f+std::sin(x*0.27f)*0.8f);
    });
    canvas.paint(panel.x,panel.y,panel.x+panel.w,panel.y+panel.h,[&](float x,float y) {
        return canvas.edge(std::fabs(dpanel(x,y)+1)-0.5f)*clamp01((panel.y+panel.h*0.6f-y)/(panel.h*0.6f));
    },[](float,float,Rgb) {return Rgb{196,212,236};});

    const SilverKeyLook keys{Rgb{14,17,26},Rgb{98,110,132},Rgb{50,58,76},Rgb{8,8,10},Rgb{150,170,204},
                             Rgb{214,222,236},Rgb{170,178,194},2.2f,0.72f};
    const SilverKeyLook powerLook{Rgb{14,17,26},Rgb{150,166,196},Rgb{88,102,132},Rgb{6,6,8},Rgb{160,180,212},
                                  Rgb{30,36,52},Rgb{24,28,40},1.2f,0.75f};
    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(deviceNavigatorButton(profile,button))continue;
        const SDL_Rect key=shifted(button.bounds);
        const bool power=button.key==keyIdPower;
        paintSilverKey(canvas,key,deviceButtonCorner(profile,key),down(button.key),button.icon,power ? 0.45f : 1.1f,
                       power ? powerLook : keys,!power);
        if(power) {
            // The green charge light: a short bar on the key's upper half.
            const float lx=key.x+key.w*0.5f,ly0=key.y+6,ly1=key.y+14;
            canvas.paint(lx-3,ly0-3,lx+3,ly1+3,[&](float x,float y) {return canvas.edge(segment(x,y,lx,ly0,lx,ly1)-1.3f);},
                         [](float,float,Rgb) {return Rgb{70,200,96};});
        }
    }
    // Black rounded-square five-way with a dark oval select key.
    if(profile.navigator.w>0)
        paintNavigator(canvas,profile,ox,pressed,{Rgb{6,7,10},Rgb{84,88,98},Rgb{20,21,25},Rgb{26,27,31},
                                                  Rgb{48,50,56},Rgb{150,156,172},7,0.45f,0.3f,0.7f,
                                                  Rgb{4,4,6},Rgb{64,66,74},Rgb{26,27,32},Rgb{120,124,136}});
}

// Palm Z22: white case, a bevel under the screen and silver controls.
void paintPalmZ22Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float h=profile.height;
    const int ox=(width-profile.width)/2;
    canvas.paint(0,0,width,h,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float side=(x-width*0.5f)/(width*0.5f);
        return mix(Rgb{246,246,244},Rgb{219,221,220},y/h)*(1-0.06f*side*side);
    });
    constexpr float bevel=6;
    canvas.paint(0,0,width,bevel,[](float,float) {return 1.f;},[](float,float y,Rgb) {
        return mix(Rgb{159,162,161},Rgb{246,247,245},std::sqrt(y/bevel));
    });
    const SilverKeyLook keys{Rgb{83,87,85},Rgb{249,249,247},Rgb{210,213,212},Rgb{18,20,19},Rgb{248,249,247},
                             Rgb{62,71,66},Rgb{119,124,121},1.5f,0.67f};
    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(deviceNavigatorButton(profile,button))continue;
        SDL_Rect key=button.bounds;
        key.x+=ox;
        const bool held=(pressed&deviceKeyBit(button.key))!=0;
        const bool power=button.key==keyIdPower;
        paintSilverKey(canvas,key,deviceButtonCorner(profile,button),held,button.icon,1,keys,!power);
        if(power) {
            const float x=key.x+key.w*0.5f,y=key.y+key.h*0.5f;
            canvas.paint(x-3,y-8,x+3,y+8,[&](float px,float py) {
                return canvas.edge(segment(px,py,x,y-5,x,y+5)-1.7f);
            },[&](float,float,Rgb) {return held ? Rgb{29,74,60} : Rgb{36,106,80};});
        }
    }
    paintNavigator(canvas,profile,ox,pressed,{Rgb{48,50,50},Rgb{250,250,249},Rgb{157,162,160},Rgb{213,216,214},
                                               Rgb{241,242,240},Rgb{255,255,255},7,0.36f,0.24f,0.68f,
                                               Rgb{57,61,58},Rgb{250,250,248},Rgb{216,219,217},Rgb{253,253,252}});
}

// Pilot: round keys in dark collars, two scroll bars and a teal power key.
void paintPilotControls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    const bool early=profile.style==DeviceControlStyle::pilotEarly;
    const bool personal=profile.style==DeviceControlStyle::pilotPersonal;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    auto all=[&](float,float) {return 1.f;};
    auto shifted=[&](SDL_Rect r) {r.x+=ox;return r;};
    const Rgb body=early ? Rgb{58,67,66} : personal ? Rgb{66,64,68} : Rgb{60,62,63};
    const float lip=early ? 16.f : 5.f, curve=early ? 14.f : 9.f;
    auto seam=[&](float x) {const float t=(x-width*0.5f)/(width*0.5f);return H-lip-curve*t*t;};
    canvas.paint(0,0,width,H,all,[&](float x,float y,Rgb) {
        Rgb c=mix(body*1.08f,body*0.8f,std::pow(y/H,1.2f))+Rgb{8,8,8}*speckle(x,y);
        if(y>seam(x))c=c*0.72f;
        const float t=std::fabs(x-width*0.5f)/(width*0.5f);
        return c*(1-0.16f*t*t);
    });
    canvas.paint(0,H-lip-curve-2,width,H,[&](float x,float y) {return canvas.edge(std::fabs(y-seam(x))-0.6f);},
                 [](float,float,Rgb) {return Rgb{18,19,19};});
    canvas.paint(0,H-lip-curve-2,width,H,[&](float x,float y) {return canvas.edge(std::fabs(y-seam(x)+1.4f)-0.5f)*0.5f;},
                 [](float,float,Rgb) {return Rgb{112,116,114};});
    canvas.paint(0,0,width,3,[&](float,float y) {return canvas.edge(y-1.2f);},[](float,float,Rgb) {return Rgb{18,19,18};});
    canvas.paint(0,0,width,9,[&](float,float y) {return canvas.edge(std::fabs(y-3.6f)-1.2f)*0.5f;},
                 [](float,float,Rgb) {return Rgb{108,112,110};});

    const SilverKeyLook keyLook{Rgb{14,14,15},Rgb{88,90,92},Rgb{40,42,44},Rgb{14,14,14},Rgb{108,110,112},
                                Rgb{208,212,206},Rgb{150,154,150},1.4f,0.7f,0.3f};
    const SilverKeyLook barLook{Rgb{16,16,17},Rgb{92,94,96},Rgb{54,56,58},Rgb{10,10,10},Rgb{104,106,108},
                                Rgb{196,200,196},Rgb{140,144,140},1.4f,0.72f};
    const DeviceButton* power=nullptr;
    for(size_t i=0;i<profile.count;++i) {
        const auto& button=profile.buttons[i];
        if(button.key==keyIdPower) {power=&button;continue;}
        const SDL_Rect key=shifted(button.bounds);
        const float corner=deviceButtonCorner(profile,button);
        if(button.key==keyIdUp || button.key==keyIdDown) {
            const bool held=down(button.key),up=button.key==keyIdUp;
            paintSilverKey(canvas,key,corner,held,button.icon,1,barLook,false);
            // A small printed triangle pointing up or down.
            const float tx=key.x+key.w*0.5f,ty=key.y+key.h*0.5f+(held ? 0.7f : 0),s=up ? -1 : 1;
            const std::array<std::array<float,2>,3> tri{{{tx-5,ty-2.5f*s},{tx+5,ty-2.5f*s},{tx,ty+3.5f*s}}};
            canvas.paint(tx-7,ty-6,tx+7,ty+6,[&](float x,float y) {return canvas.edge(polygon(x,y,tri));},
                         [&](float,float,Rgb) {return held ? barLook.inkHeld : barLook.ink;});
            continue;
        }
        // The collar is the hit area; the key sits 5 units inside it.
        canvas.paint(key.x-2,key.y-2,key.x+key.w+2,key.y+key.h+3,[&](float x,float y) {
            return canvas.edge(deviceRoundedDistance(key,corner,x,y));
        },[&](float x,float y,Rgb) {return mix(Rgb{30,31,32},Rgb{18,19,19},clamp01((y-key.y)/key.h))+Rgb{4,4,4}*speckle(x,y);});
        canvas.paint(key.x-2,key.y-2,key.x+key.w+2,key.y+key.h+3,[&](float x,float y) {
            return canvas.edge(std::fabs(deviceRoundedDistance(key,corner,x,y)-0.8f)-0.5f)*clamp01((y-key.y)/key.h-0.2f)*0.7f;
        },[](float,float,Rgb) {return Rgb{106,110,108};});
        paintSilverKey(canvas,key,corner,down(button.key),button.icon,early ? 0.9f : 1.05f,keyLook,true,early ? 3 : 5);
    }
    if(power)paintTealPower(canvas,profile,power,ox,pressed);
}

// iPAQ 210: gloss black, a thin strip of four flat keys split by seams, each with a lighter
// lip along its bottom, and a polished chrome shield five-way with a recessed select key.
void paintIpaq210Controls(Canvas& canvas, const DeviceControlProfile& profile, int width, DeviceKeyMask pressed) {
    const float H=profile.height;
    const int ox=(width-profile.width)/2;
    auto down=[&](KeyId key) {return (pressed&deviceKeyBit(key))!=0;};
    paintIpaqBody(canvas,width,H,30,Rgb{30,31,35},Rgb{12,12,15},3);
    // A soft gloss reflection across the top edge.
    canvas.paint(0,0,width,10,[](float,float) {return 1.f;},[&](float,float y,Rgb c) {
        return c+Rgb{8,8,10}*std::exp(-std::pow((y-3)/3,2.f));
    });
    // The key strip: near black with a lit top edge and a dark lower one.
    const float b0=8,b1=84;
    canvas.paint(0,b0-1,width,b1+1,[&](float,float y) {return canvas.edge(std::fabs(y-(b0+b1)*0.5f)-(b1-b0)*0.5f);},
                 [](float,float,Rgb) {return Rgb{8,8,10};});
    canvas.paint(0,b0-2,width,b0+2,[&](float,float y) {return canvas.edge(std::fabs(y-b0)-0.5f)*0.6f;},
                 [](float,float,Rgb) {return Rgb{78,81,90};});
    canvas.paint(0,b1-2,width,b1+2,[&](float,float y) {return canvas.edge(std::fabs(y-b1)-0.5f)*0.5f;},
                 [](float,float,Rgb) {return Rgb{60,62,70};});
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(deviceNavigatorButton(profile,b))continue;
        SDL_Rect r=b.bounds;r.x+=ox;
        const bool held=down(b.key);
        const float corner=deviceButtonCorner(profile,r),sink=held ? 0.8f : 0,lip=r.y+r.h*0.7f;
        auto d=[&](float x,float y) {return deviceRoundedDistance(r,corner,x,y);};
        // Flat face, then a lighter matte lip along the bottom.
        canvas.paint(r.x-2,r.y-2,r.x+r.w+2,r.y+r.h+2,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
            Rgb c=y<lip ? mix(Rgb{22,23,27},Rgb{15,16,19},clamp01((y-r.y)/(lip-r.y)))
                        : mix(Rgb{40,41,46},Rgb{32,33,37},clamp01((y-lip)/(r.y+r.h-lip)));
            c=c*(1-0.6f*canvas.edge(std::fabs(y-lip)-0.5f))+Rgb{3,3,3}*speckle(x,y);
            return held ? c*(0.45f+0.15f*clamp01(-d(x,y-2)/4)) : c;
        });
        canvas.paint(r.x,r.y-1,r.x+r.w,r.y+2,[&](float x,float y) {
            return canvas.edge(std::fabs(y-r.y-0.8f)-0.35f)*canvas.edge(d(x,y))*(held ? 0.1f : 0.35f);
        },[](float,float,Rgb) {return Rgb{96,100,110};});
        const Rgb ink=held ? Rgb{92,95,102} : Rgb{206,209,216};
        const float k=1.35f,cx=r.x+r.w*0.5f,cy=r.y+(lip-r.y)*0.5f+sink,reach=11*k;
        canvas.paint(cx-reach,cy-reach,cx+reach,cy+reach,[&](float x,float y) {
            return canvas.edge(iconDistance(b.icon,(x-cx)/k,(y-cy)/k)*k-0.6f*k);
        },[&](float,float,Rgb) {return ink;});
    }
    // The chrome shield: wide, small top corners, a slight taper to big rounded lower corners.
    SDL_Rect n=profile.navigator,sel=profile.select;n.x+=ox;sel.x+=ox;
    const float ncx=n.x+n.w*0.5f,ncy=n.y+n.h*0.5f,topCorner=5,bottomCorner=38,taper=0.04f,rim=11;
    auto shield=[&](float x,float y) {
        const float half=n.w*0.5f*(1-taper*clamp01((y-n.y)/n.h)),r=y<ncy ? topCorner : bottomCorner;
        const float qx=std::fabs(x-ncx)-half+r,qy=std::fabs(y-ncy)-n.h*0.5f+r;
        return std::hypot(std::max(qx,0.f),std::max(qy,0.f))+std::min(std::max(qx,qy),0.f)-r;
    };
    const float x0=n.x-4,y0=n.y-3,x1=n.x+n.w+4,y1=n.y+n.h+6;
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return clamp01((2.5f-shield(x,y-2.2f))/5)*0.7f;},
                 [](float,float,Rgb) {return Rgb{0,0,0};});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(shield(x,y)-1.3f);},
                 [](float,float,Rgb) {return Rgb{4,4,6};});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {return canvas.edge(shield(x,y));},[&](float x,float y,Rgb) {
        const float t=clamp01((y-n.y)/n.h),d=shield(x,y),side=std::fabs(x-ncx)/(n.w*0.5f);
        // Polished chrome: bright on top, a darker band across the middle, light again lower down.
        Rgb c=t<0.4f ? mix(Rgb{246,247,250},Rgb{184,187,194},t/0.4f) : mix(Rgb{184,187,194},Rgb{220,222,227},(t-0.4f)/0.6f);
        // The bevelled rim: lit along the top, in shadow down the sides and bright on the bottom lip.
        if(d>-rim) {
            const float lit=y<n.y+rim+2 ? 1.06f : t>0.82f ? 1.02f : 0.68f+0.1f*(1-side)*(x<ncx ? 1.4f : 0.6f);
            c=c*lit;
        }
        c=c*(1-0.35f*canvas.edge(std::fabs(d+rim)-0.4f))*(1-0.3f*clamp01(1+d/1.2f));
        return c*(1-0.5f*navigatorHeld(n,x,y,pressed));
    });
    // A highlight along the top edge and a fine light line inside the rim's crease.
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(shield(x,y)+0.8f)-0.35f)*0.7f*clamp01((ncy-y)/(n.h*0.5f))*
               (1-navigatorHeld(n,x,y,pressed)*0.7f);
    },[](float,float,Rgb) {return Rgb{255,255,255};});
    canvas.paint(x0,y0,x1,y1,[&](float x,float y) {
        return canvas.edge(std::fabs(shield(x,y)+rim+1.1f)-0.35f)*0.5f*(1-navigatorHeld(n,x,y,pressed)*0.7f);
    },[](float,float,Rgb) {return Rgb{255,255,255};});
    // Select: a dark recessed rounded rectangle with a lighter inner face low inside it.
    const bool held=down(keyIdSelect);
    const float sc=profile.selectCorner,sink=held ? 1.f : 0;
    auto ds=[&](float x,float y) {return deviceRoundedDistance(sel,sc,x,y);};
    canvas.paint(sel.x-3,sel.y-3,sel.x+sel.w+3,sel.y+sel.h+3,[&](float x,float y) {return canvas.edge(ds(x,y)-1.5f);},
                 [](float,float,Rgb) {return Rgb{70,72,78};});
    canvas.paint(sel.x-3,sel.y-3,sel.x+sel.w+3,sel.y+sel.h+3,[&](float x,float y) {return canvas.edge(ds(x,y));},
                 [&](float,float y,Rgb) {return mix(Rgb{12,12,15},Rgb{30,31,36},clamp01((y-sel.y)/sel.h));});
    // The recess's upper wall catches a crescent of light.
    canvas.paint(sel.x,sel.y,sel.x+sel.w,sel.y+sel.h*0.5f,[&](float x,float y) {
        const float u=(x-sel.x-sel.w*0.5f)/(sel.w*0.36f),v=(y-sel.y-sel.h*0.36f)/(sel.h*0.2f);
        return clamp01(1-std::fabs(std::hypot(u,v)-1)*3)*clamp01(-v)*canvas.edge(ds(x,y)+2)*(held ? 0.2f : 0.7f);
    },[](float,float,Rgb) {return Rgb{214,216,222};});
    const SDL_Rect face{sel.x+5,sel.y+int(sel.h*0.4f),sel.w-10,sel.h-int(sel.h*0.4f)-5};
    auto df=[&](float x,float y) {return deviceRoundedDistance(face,4,x,y-sink);};
    canvas.paint(face.x-1,face.y-1,face.x+face.w+1,face.y+face.h+2,[&](float x,float y) {return canvas.edge(df(x,y));},
                 [&](float,float y,Rgb) {
        const Rgb c=mix(Rgb{214,216,222},Rgb{156,160,168},clamp01((y-face.y-sink)/face.h));
        return held ? c*0.5f : c;
    });
}

// AlphaSmart Dana: black moulded body, dark grey sculpted keys in a near-black well, white
// italic legends with the function layer in yellow. The top row's caps are a lighter grey.
const Rgb danaWhite{236,236,230},danaYellow{238,202,74},danaGlow{226,146,44};

// Distance to italic text from the stroke font, centred on x like tg50TextDistance.
float danaTextDistance(const char* text, float x, float y, float size) {
    return tg50TextDistance(text,x-0.2f*(6*size-y),y,size);
}

void paintDanaKey(Canvas& canvas, const DanaKeyArt& key, bool held) {
    const SDL_Rect& b=key.bounds;
    const SDL_Rect cap{b.x+2,b.y+2,b.w-4,b.h-4};
    const float sink=held ? 1.2f : 0;
    const Rgb skirt=key.topRow ? Rgb{86,90,100} : Rgb{58,60,67};
    const Rgb faceTop=key.topRow ? Rgb{104,108,119} : Rgb{70,72,80};
    const Rgb faceBottom=key.topRow ? Rgb{84,88,98} : Rgb{54,56,63};
    // Cap outline and skirt: the top skirt catches the light, the bottom one is in shadow.
    auto outer=[&](float x,float y) {return deviceRoundedDistance(cap,3.5f,x,y);};
    const SDL_Rect face{cap.x+4,cap.y+int(held ? 2 : 1),cap.w-8,cap.h-int(held ? 4 : 6)};
    auto top=[&](float x,float y) {return deviceRoundedDistance(face,3,x,y-sink*0.4f);};
    canvas.paint(cap.x-1,cap.y-1,cap.x+cap.w+1,cap.y+cap.h+1,[&](float x,float y) {return canvas.edge(outer(x,y));},
                 [&](float x,float y,Rgb) {
        const float down=clamp01((y-cap.y)/cap.h),side=std::fabs(x-cap.x-cap.w*0.5f)/(cap.w*0.5f);
        Rgb c=mix(skirt*1.22f,skirt*0.62f,down)*(1-0.18f*side*side);
        return held ? c*0.62f : c;
    });
    // Top face, slightly dished: brighter at the back, darker towards the typist.
    canvas.paint(face.x-1,face.y-1,face.x+face.w+1,face.y+face.h+2,[&](float x,float y) {return canvas.edge(top(x,y));},
                 [&](float x,float y,Rgb) {
        const float t=clamp01((y-face.y)/face.h);
        const float dish=std::pow(std::fabs(x-face.x-face.w*0.5f)/(face.w*0.5f),2.f);
        Rgb c=mix(faceTop,faceBottom,t)*(0.96f+0.06f*dish)+Rgb{3,3,3}*speckle(x,y);
        // Held: darker, with the well's shadow over its top edge.
        return held ? c*(0.55f+0.12f*clamp01((y-face.y-2)/5)) : c;
    });
    canvas.paint(face.x,face.y-1,face.x+face.w,face.y+3,[&](float x,float y) {
        return canvas.edge(std::fabs(top(x,y)+0.7f)-0.3f)*clamp01((face.y+2-y)/2)*(held ? 0.12f : 0.45f);
    },[](float,float,Rgb) {return Rgb{190,194,206};});

    // Legends glow amber while held, as on the other keyboards; yellow ones stay yellow.
    const Rgb ink=held ? danaGlow : danaWhite,second=held ? danaYellow*0.85f : danaYellow;
    const float fx=face.x+2.5f,fw=face.w-4.f,fy=face.y+sink*0.4f;
    auto text=[&](const char* t,float tx,float ty,float size,Rgb colour,bool centre) {
        // Shrinks to fit the face; centre puts x mid-line, otherwise x is the left edge.
        size=std::min(size,fw/std::max(1.f,tg50TextWidth(t,1)+1.5f));
        const float w=tg50TextWidth(t,size),cx=centre ? tx : tx+w*0.5f;
        const float weight=std::max(0.42f,0.42f*size+0.08f);
        canvas.paint(cx-w*0.5f-3,ty-2*size-1,cx+w*0.5f+3,ty+8*size+1,[&](float x,float y) {
            return canvas.edge(danaTextDistance(t,x-cx,y-ty,size)-weight);
        },[&](float,float,Rgb) {return colour;});
    };
    auto lines=[&](const char* t,float tx,float ty,float size,Rgb colour,bool centre) {
        std::string all(t);size_t at=0;int row=0;
        while(at<=all.size()) {
            const size_t end=std::min(all.find('\n',at),all.size());
            text(all.substr(at,end-at).c_str(),tx,ty+row*8.6f*size,size,colour,centre);
            at=end+1;++row;
        }
    };
    auto shape=[&](auto distance,Rgb colour) {
        canvas.paint(face.x-2,face.y-2,face.x+face.w+2,face.y+face.h+3,[&](float x,float y) {return canvas.edge(distance(x,y));},
                     [&](float,float,Rgb) {return colour;});
    };
    // Thin arrow from (ax,ay) to its head at (hx,hy).
    auto arrow=[&](float ax,float ay,float hx,float hy,float head) {
        const float len=std::hypot(hx-ax,hy-ay),ux=(hx-ax)/len,uy=(hy-ay)/len;
        return [=](float x,float y) {
            float d=segment(x,y,ax,ay,hx,hy);
            d=std::min(d,segment(x,y,hx,hy,hx-ux*head-uy*head*0.6f,hy-uy*head+ux*head*0.6f));
            d=std::min(d,segment(x,y,hx,hy,hx-ux*head+uy*head*0.6f,hy-uy*head-ux*head*0.6f));
            return d-0.5f;
        };
    };
    const float cx=face.x+face.w*0.5f,cy=fy+face.h*0.5f;
    const size_t chars=std::strlen(key.legend);
    if(key.topRow) {
        // Words centred, the function layer on a second line.
        const bool two=*key.second || key.mark==DanaKeyMark::apps;
        const float size=chars<=2 ? 1.0f : 0.62f;
        lines(key.legend,cx,two ? fy+2.4f : cy-3*size,size,ink,true);
        if(*key.second)lines(key.second,cx,fy+10.4f,0.62f,second,true);
    } else if(*key.upper) {
        text(key.upper,fx,fy+2.2f,1.0f,ink,false);
        text(key.legend,fx,fy+15.f,1.0f,ink,false);
    } else if(chars==1) {
        text(key.legend,fx+0.5f,fy+3,1.3f,ink,false);
    } else if(*key.legend) {
        lines(key.legend,fx,fy+2.f,0.66f,ink,false);
    }
    const bool arrowKey=key.mark>=DanaKeyMark::up && key.mark<=DanaKeyMark::right;
    if(!key.topRow && *key.second && !arrowKey) {
        // Function-layer word at the lower right.
        const float size=std::min(0.62f,fw/std::max(1.f,tg50TextWidth(key.second,1)+1.5f));
        text(key.second,face.x+face.w-2-tg50TextWidth(key.second,size)*0.5f,face.y+face.h-6*size-2+sink*0.4f,size,second,true);
    }
    switch(key.mark) {
        case DanaKeyMark::tab:
            shape([&](float x,float y) {
                const float l=fx+1,r=fx+13,a=fy+13,c=fy+17;
                return std::min({arrow(r,a,l,a,2.4f)(x,y),segment(x,y,l-0.6f,a-2.2f,l-0.6f,a+1.6f)-0.5f,
                                 arrow(l,c,r,c,2.4f)(x,y),segment(x,y,r+0.6f,c-1.6f,r+0.6f,c+2.2f)-0.5f});
            },ink);
            break;
        case DanaKeyMark::backspace:
            shape([&](float x,float y) {return arrow(fx+18,fy+15,fx+1,fy+15,2.6f)(x,y);},ink);
            break;
        case DanaKeyMark::enter:
            shape([&](float x,float y) {
                const float l=fx+1,r=fx+15,ay=fy+16;
                return std::min(arrow(r,ay,l,ay,2.6f)(x,y),segment(x,y,r,ay,r,ay-4)-0.5f);
            },ink);
            break;
        case DanaKeyMark::up: case DanaKeyMark::down: case DanaKeyMark::left: case DanaKeyMark::right: {
            // Up has its function word above the arrow, the others below it.
            const bool up=key.mark==DanaKeyMark::up;
            const float size=0.6f,word=up ? fy+2.f : face.y+face.h-6*size-2.5f+sink*0.4f;
            text(key.second,cx,word,size,second,true);
            const float ax=cx,ay=up ? fy+14.5f : fy+6.5f;
            float dx=0,dy=0;
            if(key.mark==DanaKeyMark::up)dy=-1;
            if(key.mark==DanaKeyMark::down)dy=1;
            if(key.mark==DanaKeyMark::left)dx=-1;
            if(key.mark==DanaKeyMark::right)dx=1;
            const float half=dx!=0 ? 6.f : 4.f;
            shape([&](float x,float y) {return arrow(ax-dx*half,ay-dy*half,ax+dx*half,ay+dy*half,2.4f)(x,y);},ink);
            break;
        }
        case DanaKeyMark::command:
            // Command loop sign, then the yellow check.
            shape([&](float x,float y) {
                // Four side lines run on past the square into a loop at each corner.
                const float px=fx+5,py=fy+6,h=1.7f,r=1.3f,e=h+r;
                float d=1e9f;
                for(float k:{-h,h}) {
                    d=std::min({d,segment(x,y,px+k,py-e,px+k,py+e),segment(x,y,px-e,py+k,px+e,py+k)});
                    for(float m:{-e,e})d=std::min(d,ring(x,y,px+(k<0 ? -e : e),py+m,r));
                }
                return d-0.45f;
            },ink);
            shape([&](float x,float y) {
                const float px=fx+18,py=fy+8;
                return std::min(segment(x,y,px-3,py,px-1,py+2.6f),segment(x,y,px-1,py+2.6f,px+3,py-3.4f))-0.55f;
            },second);
            text("cmd",fx,face.y+face.h-6*0.66f-2.5f+sink*0.4f,0.66f,ink,false);
            break;
        case DanaKeyMark::apps: {
            const float k=0.42f,ix=cx,iy=fy+13.5f;
            shape([&](float x,float y) {return iconDistance(DeviceControlIcon::home,(x-ix)/k,(y-iy)/k)*k-0.5f;},second);
            break;
        }
        case DanaKeyMark::none: break;
    }
}

void paintDanaKeyboard(Canvas& canvas, const DanaKeysHeld& held) {
    const auto& art=danaKeyboardArt();
    const float W=art.width,H=art.height;
    // Body: black moulded plastic with a faint blue cast, lit from above.
    canvas.paint(0,0,W,H,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float t=clamp01(y/H),side=std::fabs(x-W*0.5f)/(W*0.5f);
        return mix(Rgb{62,66,80},Rgb{40,43,53},t)*(1-0.1f*side*side)+Rgb{4,4,5}*speckle(x*0.7f,y*0.7f);
    });
    // The LCD bezel's lower edge, and the rounded foot.
    canvas.paint(0,0,W,4,[&](float,float y) {return canvas.edge(y-1.2f);},[](float,float,Rgb) {return Rgb{20,21,26};});
    canvas.paint(0,0,W,5,[&](float,float y) {return canvas.edge(std::fabs(y-2.4f)-0.5f)*0.55f;},[](float,float,Rgb) {return Rgb{120,126,142};});
    canvas.paint(0,H-4,W,H,[&](float,float y) {return canvas.edge(std::fabs(y-H+1.2f)-1.f)*0.7f;},[](float,float,Rgb) {return Rgb{24,26,32};});
    // The well, with a pale lip where the body meets it below.
    const SDL_Rect a=art.well,b=art.arrowWell;
    auto well=[&](float x,float y) {return std::min(deviceRoundedDistance(a,3,x,y),deviceRoundedDistance(b,3,x,y));};
    canvas.paint(0,a.y-3,W,b.y+b.h+3,[&](float x,float y) {
        return canvas.edge(std::fabs(well(x,y)-1.1f)-0.5f)*clamp01((y-a.y)/(b.y+b.h-a.y))*0.5f;
    },[](float,float,Rgb) {return Rgb{118,124,140};});
    canvas.paint(0,a.y-1,W,b.y+b.h+1,[&](float x,float y) {return canvas.edge(well(x,y));},[](float,float,Rgb) {return Rgb{14,15,19};});
    for(size_t i=0;i<art.count;++i)paintDanaKey(canvas,art.keys[i],held.Held(i));
}

// Tapwave Zodiac: original vector art on a rounded matte charcoal body with a black bezel where it
// meets the LCD. Round power, Function and Home keys, the stick as a dark dimpled knob on a light
// grey collar in a small well that follows the held position, four silver Action keys in a dark
// round recess with coloured dots, speaker slots, and slim trigger tabs and a Bluetooth lamp as
// stand-ins for the keys on the top edge. Paints the body from x0 to x1 and 0 to h and the keys of
// one section authored from x0 to x1, in the section's own units; screenHeight places around
// keys on a panel taller than authored.
float smoothMax(float a, float b, float k) {return 0.5f*(a+b+std::sqrt((a-b)*(a-b)+k*k));}
// Signed distance to one Action key: the part of the recess's quarter facing (ux,uy) inside an
// outer circle and a wider circle further out, kept off the diagonals; rounded tips.
float zodiacActionKey(float x, float y, float cx, float cy, float ux, float uy, float outer) {
    const float inner=outer*0.32f,tip=0.70f;
    const float far=(outer*outer-inner*inner)/(2*(outer*std::cos(tip)-inner)),wide=far-inner;
    const float dx=x-cx,dy=y-cy;
    const float a=std::hypot(dx,dy)-outer;
    const float b=std::hypot(dx-ux*far,dy-uy*far)-wide;
    const float gap=outer*0.07f-std::min(std::fabs(dx+dy),std::fabs(dx-dy))*0.70710678f;
    const float side=-(dx*ux+dy*uy);
    return smoothMax(smoothMax(smoothMax(a,b,3.f),gap,3.f),side,1.f);
}
void paintZodiacControls(Canvas& canvas, const DeviceControlProfile& profile, DeviceKeyMask pressed,
                         DeviceStick stick, DeviceControlSection section, float x0, float x1, float h,
                         int screenHeight=0) {
    auto down=[&](KeyId key) {return key!=keyInvalid && (pressed&deviceKeyBit(key))!=0;};
    const bool around=section==DeviceControlSection::around;
    // Around keys below the triggers move down this far on a taller panel, as deviceAroundTop.
    const float top=around ? float(std::max(0,screenHeight*profile.unit-profile.panelHeight)/2) : 0;
    // The body: square where it meets the LCD (past the panel's inner edge, or above the strip),
    // rounded at the outer corners. Around, the right panel is authored from x 150.
    const bool right=around && x0>0;
    const float bezel=3;
    const float bl=around ? (right ? x0-40 : x0) : x0,br=around ? (right ? x1 : x1+40) : x1;
    const float bt=around ? 0 : -40,bb=h;
    auto body=[&](float x,float y) {
        const float r=y<(bt+bb)*0.5f ? 26.f : 44.f;
        const SDL_Rect rect{int(bl),int(bt),int(br-bl),int(bb-bt)};
        return deviceRoundedDistance(rect,r,x,y);
    };
    // Distance from the LCD's edge, where the black bezel sits.
    auto fromLcd=[&](float x,float y) {return around ? (right ? x-x0 : x1-x) : y;};
    canvas.paint(x0,0,x1,h,[](float,float) {return 1.f;},[](float,float,Rgb) {return Rgb{0,0,0};});
    canvas.paint(x0,0,x1,h,[&](float x,float y) {return canvas.edge(body(x,y));},[&](float x,float y,Rgb) {
        Rgb c=mix(Rgb{60,62,67},Rgb{40,41,45},std::pow(clamp01(y/h),1.1f));
        // Matte, falling off towards the rounded outer edge and the bezel.
        c=c*(1-0.28f*clamp01(1+body(x,y)/16))*(1-0.18f*clamp01(1-(fromLcd(x,y)-bezel)/10));
        return c+Rgb{3,3,3}*speckle(x,y);
    });
    // A soft sheen along the outer edge, strongest at the top.
    canvas.paint(x0,0,x1,h,[&](float x,float y) {
        return canvas.edge(std::fabs(body(x,y)+1.4f)-0.6f)*(0.18f+0.25f*clamp01(1-y/h));
    },[](float,float,Rgb) {return Rgb{128,132,140};});
    // The black bezel round the LCD with a faint lip where the body starts.
    canvas.paint(x0,0,x1,h,[&](float x,float y) {return canvas.edge(fromLcd(x,y)-bezel);},
                 [](float,float,Rgb) {return Rgb{6,6,8};});
    canvas.paint(x0,0,x1,h,[&](float x,float y) {return canvas.edge(std::fabs(fromLcd(x,y)-bezel-0.6f)-0.4f)*0.5f;},
                 [](float,float,Rgb) {return Rgb{100,104,112};});
    // Speaker slots: three short slanted slots below the left keys and below the Action keys.
    auto slots=[&](float sx,float sy) {
        for(int i=-1;i<=1;++i) {
            const float ax=sx+i*5.5f+1.3f,ay=sy-5.5f,bx=sx+i*5.5f-1.3f,by=sy+5.5f;
            canvas.paint(sx-12,sy-8,sx+12,sy+9,[&](float x,float y) {return canvas.edge(segment(x,y-0.8f,ax,ay,bx,by)-1.3f)*0.6f;},
                         [](float,float,Rgb) {return Rgb{104,108,116};});
            canvas.paint(sx-12,sy-8,sx+12,sy+9,[&](float x,float y) {return canvas.edge(segment(x,y,ax,ay,bx,by)-1.3f);},
                         [&](float,float y,Rgb) {return mix(Rgb{6,6,8},Rgb{20,21,24},clamp01((y-sy+4)/9));});
        }
    };
    if(around) {if(right) slots(244,246+top); else slots(50,246+top);}
    else {slots(81,182);slots(400,182);}
    // A dark rim and inner shadow round a pressed key, and a light ring just outside it.
    auto pressedRim=[&](float bx0,float by0,float bx1,float by1,auto d) {
        canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(std::fabs(d(x,y)-1.6f)-0.9f)*0.85f;},
                     [](float,float,Rgb) {return Rgb{196,206,222};});
    };
    auto innerShadow=[&](float bx0,float by0,float bx1,float by1,auto d,float strength) {
        canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {
            const float inside=-d(x,y);
            return inside>0 ? clamp01(1-inside/4.5f)*clamp01(0.4f-d(x,y+2.5f)/3)*strength : 0.f;
        },[](float,float,Rgb) {return Rgb{0,0,0};});
    };
    bool recessDone=false;
    for(size_t i=0;i<profile.count;++i) {
        const auto& b=profile.buttons[i];
        if(b.section!=section || b.bounds.x<x0 || b.bounds.x>=x1)continue;
        SDL_Rect r=b.bounds;
        const float dy=around ? float(deviceAroundTop(profile,b,screenHeight)) : 0;
        r.y+=int(dy);
        const float cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f;
        const float bx0=r.x-8,by0=r.y-8,bx1=r.x+r.w+8,by1=r.y+r.h+10;
        const bool held=down(b.key);
        if(b.icon==DeviceControlIcon::stick) {
            const float well=r.w*0.5f,knob=r.w*deviceStickKnob,collar=knob*1.22f,travel=r.w*deviceStickTravel;
            const float kx=cx+stick.x*travel,ky=cy+stick.y*travel;
            // A low raised ring round the well, then the dark well with a lit lower lip.
            canvas.paint(bx0-6,by0-6,bx1+6,by1+6,[&](float x,float y) {
                return clamp01((well+9-std::hypot(x-cx,y-cy-2))/9)*0.35f;
            },[](float,float,Rgb) {return Rgb{0,0,0};});
            canvas.paint(bx0-6,by0-6,bx1+6,by1+6,[&](float x,float y) {
                return canvas.edge(std::fabs(std::hypot(x-cx,y-cy)-well-3)-2.5f)*clamp01((cy-y)/well+0.3f)*0.35f;
            },[](float,float,Rgb) {return Rgb{92,96,104};});
            // The outer part of the well slopes down from the body into the dark middle.
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy)-well);},
                         [&](float x,float y,Rgb) {
                const float slope=clamp01((std::hypot(x-cx,y-cy)-well*0.8f)/(well*0.2f));
                const Rgb deep=mix(Rgb{10,10,12},Rgb{24,25,28},clamp01((y-r.y)/r.h));
                return mix(deep,mix(Rgb{24,25,28},Rgb{46,48,52},clamp01((y-r.y)/r.h)),slope*slope);
            });
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {
                return canvas.edge(std::fabs(std::hypot(x-cx,y-cy)-well+0.6f)-0.5f)*clamp01((y-cy)/well)*0.8f;
            },[](float,float,Rgb) {return Rgb{110,114,122};});
            // The collar slides with the knob under the well's lip; its shadow first.
            auto inWell=[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy)-well+0.8f);};
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {
                return clamp01((collar+3-std::hypot(x-kx,y-ky-3))/6)*0.7f*inWell(x,y);
            },[](float,float,Rgb) {return Rgb{0,0,0};});
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(std::hypot(x-kx,y-ky)-collar)*inWell(x,y);},
                         [&](float x,float y,Rgb) {
                // Light grey, lit from the lower right as in the photos' crescent.
                const float t=clamp01(((x-kx)+(y-ky))/(2.4f*collar)+0.5f);
                const Rgb c=mix(Rgb{70,72,78},Rgb{204,206,210},t*t);
                return held ? c*0.75f : c;
            });
            // The knob: dark, slightly domed, with a dimpled face.
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(std::hypot(x-kx,y-ky+0.6f)-knob-0.8f)*0.8f;},
                         [](float,float,Rgb) {return Rgb{14,14,16};});
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(std::hypot(x-kx,y-ky)-knob);},
                         [&](float x,float y,Rgb) {
                const float d=std::hypot(x-kx,y-ky)/knob;
                Rgb c=mix(Rgb{80,82,88},Rgb{44,46,50},clamp01((y-ky+knob)/(2*knob)));
                c=c*(1-0.22f*clamp01(d*d*d));
                // Dimples: one in the middle and two rings on eight spokes.
                float dimple=std::hypot(x-kx,y-ky);
                for(int k=0;k<8;++k) {
                    const float a=degrees(22.5f+45*k),ca=std::cos(a),sa=std::sin(a);
                    for(float ring:{0.36f,0.66f})
                        dimple=std::min(dimple,std::hypot(x-kx-ca*ring*knob,y-ky-sa*ring*knob));
                }
                c=c*(1-0.45f*canvas.edge(dimple-knob*0.055f));
                return held ? c*0.62f : stick.held ? c*0.88f : c;
            });
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {
                return canvas.edge(std::fabs(std::hypot(x-kx,y-ky)-knob*0.93f)-0.45f)*clamp01((ky-y)/knob)*0.45f;
            },[](float,float,Rgb) {return Rgb{150,154,162};});
            continue;
        }
        if(b.icon==DeviceControlIcon::action && b.shape.w>0) {
            const float rx=b.shape.x+b.shape.w*0.5f,ry=b.shape.y+dy+b.shape.h*0.5f,recess=b.shape.w*0.5f;
            const float outer=recess-6;
            const float kx=cx-rx,ky=cy-ry,kl=std::hypot(kx,ky),ux=kx/kl,uy=ky/kl;
            if(!recessDone) {
                recessDone=true;
                const float px0=rx-recess-10,py0=ry-recess-10,px1=rx+recess+10,py1=ry+recess+12;
                // A raised ring round the dark recess, a lit lower lip and a shadow under the top edge.
                canvas.paint(px0,py0,px1,py1,[&](float x,float y) {
                    return canvas.edge(std::fabs(std::hypot(x-rx,y-ry)-recess-3)-2.5f)*clamp01((ry-y)/recess+0.3f)*0.35f;
                },[](float,float,Rgb) {return Rgb{92,96,104};});
                canvas.paint(px0,py0,px1,py1,[&](float x,float y) {return canvas.edge(std::hypot(x-rx,y-ry)-recess);},
                             [&](float,float y,Rgb) {return mix(Rgb{14,14,16},Rgb{30,31,35},clamp01((y-ry+recess)/(2*recess)));});
                canvas.paint(px0,py0,px1,py1,[&](float x,float y) {
                    return canvas.edge(std::fabs(std::hypot(x-rx,y-ry)-recess+0.6f)-0.5f)*clamp01((y-ry)/recess)*0.8f;
                },[](float,float,Rgb) {return Rgb{110,114,122};});
            }
            const float sink=held ? 0.8f : 0;
            auto d=[&](float x,float y) {return zodiacActionKey(x,y-sink,rx,ry,ux,uy,outer);};
            const float ax0=rx-recess,ay0=ry-recess,ax1=rx+recess,ay1=ry+recess;
            // Cast shadow, dark seam, then the silver face: lighter towards the outside with a
            // shaded hollow inside, as on the real keys.
            canvas.paint(ax0,ay0,ax1,ay1,[&](float x,float y) {return clamp01((2-d(x,y-1.8f))/4)*(held ? 0.2f : 0.6f);},
                         [](float,float,Rgb) {return Rgb{0,0,0};});
            canvas.paint(ax0,ay0,ax1,ay1,[&](float x,float y) {return canvas.edge(d(x,y)-1.1f);},
                         [](float,float,Rgb) {return Rgb{8,8,10};});
            canvas.paint(ax0,ay0,ax1,ay1,[&](float x,float y) {return canvas.edge(d(x,y));},[&](float x,float y,Rgb) {
                const float along=((x-rx)*ux+(y-ry-sink)*uy)/outer;
                Rgb c=mix(Rgb{150,153,158},Rgb{214,216,220},clamp01((along-0.3f)/0.6f));
                c=c*(1-0.12f*clamp01((y-ry)/outer+0.5f));
                // The hollow: a soft darker band across the key's middle.
                c=c*(1-0.14f*clamp01(1-std::fabs(along-0.52f)/0.18f));
                c=c+Rgb{5,5,5}*speckle(x*1.5f,y*1.5f);
                return held ? c*0.58f : c;
            });
            // A bright edge on the upper side of each key.
            canvas.paint(ax0,ay0,ax1,ay1,[&](float x,float y) {
                return canvas.edge(std::fabs(d(x,y)+0.9f)-0.4f)*clamp01((ry-y)/outer+0.6f)*(held ? 0.1f : 0.55f);
            },[](float,float,Rgb) {return Rgb{244,246,250};});
            if(held) {innerShadow(ax0,ay0,ax1,ay1,d,0.55f);pressedRim(ax0,ay0,ax1,ay1,d);}
            // The coloured dot: blue top, yellow right, green bottom, red left.
            const Rgb dot=b.key==keyIdHard4 ? Rgb{48,72,200} : b.key==keyIdHard2 ? Rgb{214,170,20}
                        : b.key==keyIdHard1 ? Rgb{40,160,70} : Rgb{204,44,40};
            const float dx0=rx+ux*outer*0.6f,dy0=ry+sink+uy*outer*0.6f;
            canvas.paint(dx0-4,dy0-4,dx0+4,dy0+4,[&](float x,float y) {return canvas.edge(std::hypot(x-dx0,y-dy0)-1.9f);},
                         [&](float,float,Rgb) {return held ? dot*0.6f : dot;});
            continue;
        }
        const float corner=deviceButtonCorner(profile,b),sink=held ? 0.8f : 0;
        auto d=[&](float x,float y) {return deviceRoundedDistance(r,corner,x,y);};
        auto dk=[&](float x,float y) {return d(x,y-sink);};
        const bool silver=b.icon==DeviceControlIcon::function;
        const bool round=b.icon!=DeviceControlIcon::trigger;
        // Round keys sit in a shallow dished ring.
        if(round) {
            canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(d(x,y)-3.2f);},
                         [&](float,float y,Rgb) {return mix(Rgb{22,23,26},Rgb{44,46,50},clamp01((y-r.y+3)/(r.h+6)));});
        }
        canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return clamp01((2.5f-d(x,y-1.8f))/5)*(held ? 0.2f : 0.55f);},
                     [](float,float,Rgb) {return Rgb{0,0,0};});
        canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(d(x,y)-1.1f);},
                     [](float,float,Rgb) {return Rgb{8,8,10};});
        const Rgb hi=silver ? Rgb{222,224,228} : b.icon==DeviceControlIcon::trigger ? Rgb{88,91,97} : Rgb{86,89,95};
        const Rgb lo=silver ? Rgb{148,151,157} : Rgb{40,42,46};
        canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {return canvas.edge(dk(x,y));},[&](float x,float y,Rgb) {
            Rgb c=mix(hi,lo,clamp01((y-r.y-sink)/r.h));
            if(round) {
                // Slightly domed: a soft spot up and to the left.
                const float g=std::hypot((x-cx+r.w*0.18f)/(r.w*0.36f),(y-cy-sink+r.h*0.2f)/(r.h*0.28f));
                c=c+(silver ? Rgb{24,24,26} : Rgb{22,23,26})*std::pow(clamp01(1-g),2.f);
            }
            return held ? c*0.58f : c;
        });
        canvas.paint(bx0,by0,bx1,by1,[&](float x,float y) {
            return canvas.edge(std::fabs(dk(x,y)+0.8f)-0.35f)*clamp01((cy-y)/(r.h*0.5f))*(held ? 0.1f : 0.5f);
        },[&](float,float,Rgb) {return silver ? Rgb{250,250,252} : Rgb{150,154,162};});
        if(held) {innerShadow(bx0,by0,bx1,by1,dk,0.6f);pressedRim(bx0,by0,bx1,by1,d);}
        const float ix=cx,iy=cy+sink;
        const Rgb ink=held ? Rgb{120,124,132} : Rgb{184,188,196};
        if(b.icon==DeviceControlIcon::function) {
            canvas.paint(ix-4,iy-4,ix+4,iy+4,[&](float x,float y) {return canvas.edge(std::hypot(x-ix,y-iy)-1.9f);},
                         [&](float,float,Rgb) {return held ? Rgb{20,20,22} : Rgb{36,37,40};});
        }
        if(b.icon==DeviceControlIcon::home) {
            // A house outline: a pentagon with a pitched roof.
            const std::array<std::array<float,2>,5> house{{{0,-6.2f},{6,-1.2f},{6,5.6f},{-6,5.6f},{-6,-1.2f}}};
            canvas.paint(ix-10,iy-10,ix+10,iy+10,[&](float x,float y) {
                return canvas.edge(std::fabs(polygon(x-ix,y-iy,house))-0.85f);
            },[&](float,float,Rgb) {return ink;});
        }
        if(b.icon==DeviceControlIcon::power) {
            // The power symbol: a ring open at the top with a bar through the gap.
            canvas.paint(ix-10,iy-10,ix+10,iy+10,[&](float x,float y) {
                const float ring=arc(x,y,ix,iy+0.6f,5.4f,degrees(-50),degrees(230));
                return canvas.edge(std::min(ring,segment(x,y,ix,iy-6.4f,ix,iy-0.4f))-0.85f);
            },[&](float,float,Rgb) {return ink;});
            // The power LED right of the key: green, red or amber with a soft glow, dark grey when off.
            if(stick.lampShown) paintLedLamp(canvas,cx+28,cy,stick.lamp,1);
        }
        if(b.icon==DeviceControlIcon::bluetooth) {
            // A blue lamp in the middle with a soft glow round it.
            const Rgb lamp=held ? Rgb{50,88,170} : Rgb{86,148,255};
            canvas.paint(ix-8,iy-8,ix+8,iy+8,[&](float x,float y) {
                return clamp01(1-std::hypot(x-ix,y-iy)/7)*0.35f;
            },[&](float,float,Rgb) {return lamp;});
            canvas.paint(ix-5,iy-5,ix+5,iy+5,[&](float x,float y) {return canvas.edge(std::hypot(x-ix,y-iy)-3.f);},
                         [&](float,float,Rgb) {return lamp;});
        }
    }
}

// Sharp Zaurus SL-C3000: white keys with navy legends on a brushed silver plate, blue second
// legends printed above the keys, a white cursor ring with a blue OK in a chrome surround that
// runs on round Cancel, and five round app keys along the bottom. The lid's bezel is black with
// grey hard icons; the hinge edge has a ridged roller and small silver OK and Cancel pills.
const Rgb zaurusInk{36,42,62},zaurusBlue{40,84,176},zaurusGlow{226,146,44};

// Filled or stroked glyphs for the app keys and hard icons, about 20 units across, centred.
float zaurusGlyph(ZaurusMark mark, float x, float y) {
    switch(mark) {
        case ZaurusMark::calendar: {
            // A 3x3 grid of small squares.
            float d=1e9f;
            for(int i=-1;i<=1;++i)for(int j=-1;j<=1;++j)
                d=std::min(d,box(x,y,i*6.f-2.2f,j*6.f-2.2f,i*6.f+2.2f,j*6.f+2.2f));
            return d;
        }
        case ZaurusMark::address: {
            const float head=std::hypot(x,y+4.5f)-3.6f;
            const float body=std::max((std::hypot(x/7.5f,(y-7.5f)/6.5f)-1)*6.5f,y-7.5f);
            return std::min(head,body);
        }
        case ZaurusMark::mail:
            return std::min({std::fabs(box(x,y,-9,-6,9,6))-0.9f,segment(x,y,-9,-6,0,1.5f)-0.9f,
                             segment(x,y,9,-6,0,1.5f)-0.9f});
        case ZaurusMark::home: {
            const float house=polygon<5>(x,y,{{{-8,-0.5f},{0,-8.5f},{8,-0.5f},{8,8},{-8,8}}});
            return std::max(house,-box(x,y,-2.2f,2.2f,2.2f,8.5f));
        }
        case ZaurusMark::menu:
            return std::min({box(x,y,-8,-7,4,-4.6f),box(x,y,-8,-1.2f,4,1.2f),box(x,y,-8,4.6f,0,7),
                             polygon<3>(x,y,{{{3,3},{9,6},{3,9}}})});
        case ZaurusMark::dictionary: {
            // An open book, pages meeting at the spine.
            const float l=polygon<4>(x,y,{{{-0.6f,-5},{-9.5f,-7.5f},{-9.5f,6},{-0.6f,8.5f}}});
            const float r=polygon<4>(x,y,{{{0.6f,-5},{9.5f,-7.5f},{9.5f,6},{0.6f,8.5f}}});
            return std::min(std::fabs(l),std::fabs(r))-0.9f;
        }
        default: return 1e9f;
    }
}

// The Japanese legends come from ZaurusGlyphs.h: each bitmap is smoothed once, then read with
// bilinear filtering, whose half-way contour is the glyph's outline.
struct ZaurusGlyphMap { uint32_t code; float advance; std::vector<float> c; };
const ZaurusGlyphMap* zaurusGlyphMap(uint32_t code) {
    static const auto maps=[] {
        std::vector<ZaurusGlyphMap> m;
        const int n=zaurusGlyphGrid;
        for(const auto& g : zaurusGlyphs) {
            std::vector<float> bits(size_t(n)*n),smooth(size_t(n)*n);
            for(int y=0;y<n;++y)for(int x=0;x<n;++x) {
                const char h=g.rows[y*(n/4)+x/4];
                const int v=h<='9' ? h-'0' : h-'a'+10;
                bits[size_t(y)*n+x]=float((v>>(3-x%4))&1);
            }
            auto at=[&](int x,int y) {return x<0 || y<0 || x>=n || y>=n ? 0.f : bits[size_t(y)*n+x];};
            for(int y=0;y<n;++y)for(int x=0;x<n;++x) {
                float sum=0;
                for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i)sum+=at(x+i,y+j)*float((2-std::abs(i))*(2-std::abs(j)));
                smooth[size_t(y)*n+x]=sum/16;
            }
            m.push_back({g.code,float(g.advance)/n,std::move(smooth)});
        }
        return m;
    }();
    for(const auto& g : maps) if(g.code==code) return &g;
    return nullptr;
}
float zaurusGlyphSample(const ZaurusGlyphMap& g, float u, float v) {
    const int n=zaurusGlyphGrid;
    u-=0.5f;v-=0.5f;
    const int x=int(std::floor(u)),y=int(std::floor(v));
    const float fx=u-x,fy=v-y;
    auto at=[&](int i,int j) {return i<0 || j<0 || i>=n || j>=n ? 0.f : g.c[size_t(j)*n+i];};
    return (at(x,y)*(1-fx)+at(x+1,y)*fx)*(1-fy)+(at(x,y+1)*(1-fx)+at(x+1,y+1)*fx)*fy;
}
uint32_t zaurusNextCode(const char*& p) {
    const auto b=static_cast<unsigned char>(*p++);
    if(b<0x80)return b;
    const int more=b>=0xf0 ? 3 : b>=0xe0 ? 2 : 1;
    uint32_t c=b&(0x3f>>more);
    for(int i=0;i<more && *p;++i)c=(c<<6)|(static_cast<unsigned char>(*p++)&0x3f);
    return c;
}
// Japanese characters are an em of zaurusEm stroke font cells, on the Latin baseline.
constexpr float zaurusEm=8.f;
struct ZaurusTextItem { uint32_t code; float advance; };
std::vector<ZaurusTextItem> zaurusTextItems(const char* text, float& total) {
    std::vector<ZaurusTextItem> items;
    total=0;
    bool lastLatin=false;
    for(const char* p=text;*p;) {
        const uint32_t c=zaurusNextCode(p);
        const auto* g=c>=0x80 ? zaurusGlyphMap(c) : nullptr;
        const float advance=c<0x80 ? tg50Glyph(char(c)).advance : g ? g->advance*zaurusEm : 0;
        items.push_back({c,advance});
        total+=advance;
        lastLatin=c<0x80;
    }
    // The stroke font's advance ends in a gap.
    if(lastLatin)total-=1.8f;
    return items;
}
float zaurusTextWidth(const char* text, float size) {
    float total;
    zaurusTextItems(text,total);
    return std::max(0.f,total)*size;
}
// Latin and Japanese on one line, centred on cx, the Latin capitals from top to top+6*size.
void paintZaurusText(Canvas& canvas, const char* text, float cx, float top, float size, Rgb colour) {
    if(!*text)return;
    float total;
    const auto items=zaurusTextItems(text,total);
    const float w=total*size,weight=std::max(0.4f,0.4f*size+0.1f);
    const float em=zaurusEm*size,emTop=top+(6-zaurusGlyphAscent*zaurusEm)*size;
    const float texel=em/zaurusGlyphGrid,texelPx=texel*canvas.s;
    // Samples per pixel side when the glyph is drawn smaller than its bitmap.
    const int k=std::min(4,std::max(1,int(std::ceil(1/texelPx))));
    canvas.paint(cx-w*0.5f-3,emTop-1,cx+w*0.5f+3,top+8*size+1,[&](float x,float y) {
        float stroke=1e9f,jp=0,pen=cx-w*0.5f;
        for(const auto& item : items) {
            if(item.code<0x80) {
                const auto& g=tg50Glyph(char(item.code));
                const float gx=(x-pen)/size+g.left,gy=(y-top)/size;
                for(const auto& s : g.segments)stroke=std::min(stroke,segment(gx,gy,s[0],s[1],s[2],s[3]));
            } else if(const auto* g=zaurusGlyphMap(item.code)) {
                const float u=(x-pen)/texel,v=(y-emTop)/texel;
                if(u>-2 && v>-2 && u<zaurusGlyphGrid+2 && v<zaurusGlyphGrid+2) {
                    float sum=0;
                    for(int j=0;j<k;++j)for(int i=0;i<k;++i) {
                        const float du=((i+0.5f)/k-0.5f)/texelPx,dv=((j+0.5f)/k-0.5f)/texelPx;
                        sum+=clamp01((zaurusGlyphSample(*g,u+du,v+dv)-0.5f)*std::max(1.f,texelPx*1.4f)+0.5f);
                    }
                    jp=std::max(jp,sum/(k*k));
                }
            }
            pen+=item.advance*size;
        }
        return std::max(canvas.edge(stroke*size-weight),jp);
    },[&](float,float,Rgb) {return colour;});
}
// The number of characters in a UTF-8 string.
size_t zaurusLength(const char* text) {
    size_t n=0;
    for(const char* p=text;*p;++p)n+=(static_cast<unsigned char>(*p)&0xc0)!=0x80;
    return n;
}
// Small blue marks printed over the number row: zoom out and in, and the backlight down and up.
float zaurusBlueMark(const char* name, float x, float y) {
    const bool zoom=name[0]=='z',more=std::strchr(name,'+')!=nullptr;
    if(zoom) {
        float d=std::min(ring(x,y,-0.8f,-0.8f,2.6f),segment(x,y,1.2f,1.2f,3.4f,3.4f));
        d=std::min(d,segment(x,y,-2.2f,-0.8f,0.6f,-0.8f));
        if(more)d=std::min(d,segment(x,y,-0.8f,-2.2f,-0.8f,0.6f));
        return d-0.55f;
    }
    // A sun with a small triangle beside it pointing up or down.
    float d=ring(x,y,1.8f,0,1.4f)-0.5f;
    for(int i=0;i<8;++i) {
        const float a=degrees(45.f*i),c=std::cos(a),s=std::sin(a);
        d=std::min(d,segment(x,y,1.8f+c*2.4f,s*2.4f,1.8f+c*3.4f,s*3.4f)-0.45f);
    }
    const float t=more ? polygon<3>(x,y,{{{-5.6f,1.6f},{-1.6f,1.6f},{-3.6f,-1.8f}}})
                       : polygon<3>(x,y,{{{-5.6f,-1.6f},{-1.6f,-1.6f},{-3.6f,1.8f}}});
    return std::min(d,t);
}

struct ZaurusColours {
    Rgb bodyTop, bodyBottom, plateTop, plateBottom;
    Rgb keyTop, keyBottom, keysInk, plateInk, plateBlue;
    const char* model;
};

ZaurusColours zaurusColours(DeviceType5 device) {
    switch (device) {
        case deviceTypeAkita:
            return {{198, 201, 206}, {169, 173, 179}, {218, 221, 225}, {189, 193, 199},
                    {114, 118, 126}, {79, 84, 93}, {242, 244, 247}, zaurusInk, zaurusBlue, "SL-C1000"};
        case deviceTypeBorzoi:
            return {{49, 53, 58}, {27, 31, 35}, {61, 65, 72}, {36, 40, 46},
                    {94, 98, 106}, {56, 60, 69}, {242, 244, 247}, {224, 226, 230}, {131, 176, 232}, "SL-C3100"};
        case deviceTypeTerrier:
            return {{213, 215, 219}, {182, 185, 191}, {232, 234, 237}, {204, 207, 214},
                    {78, 83, 90}, {48, 52, 59}, {242, 244, 247}, zaurusInk, zaurusBlue, "SL-C3200"};
        default:
            return {{196, 199, 205}, {168, 171, 178}, {214, 217, 222}, {190, 193, 200},
                    {252, 252, 253}, {230, 232, 236}, zaurusInk, zaurusInk, zaurusBlue, ""};
    }
}

void paintZaurusCap(Canvas& canvas, const ZaurusKeyArt& key, bool held, const ZaurusColours& colours) {
    const SDL_Rect& b=key.bounds;
    const SDL_Rect cap{b.x+1,b.y+1,b.w-2,b.h-2};
    const float corner=std::min(cap.w,cap.h)*0.2f,sink=held ? 1.f : 0;
    auto outer=[&](float x,float y) {return deviceRoundedDistance(cap,corner,x,y);};
    // Soft shadow on the plate under the key.
    canvas.paint(cap.x-2,cap.y,cap.x+cap.w+2,cap.y+cap.h+3,[&](float x,float y) {
        return clamp01(1-outer(x,y-1.6f)/2.2f)*(held ? 0.12f : 0.28f);
    },[](float,float,Rgb) {return Rgb{90,94,104};});
    // Skirt, lighter at the top, then the outline.
    canvas.paint(cap.x-1,cap.y-1,cap.x+cap.w+1,cap.y+cap.h+1,[&](float x,float y) {return canvas.edge(outer(x,y));},
                 [&](float,float y,Rgb) {
        const Rgb c=mix(Rgb{238,240,244},Rgb{168,172,182},clamp01((y-cap.y)/cap.h));
        return held ? c*0.82f : c;
    });
    canvas.paint(cap.x-1,cap.y-1,cap.x+cap.w+1,cap.y+cap.h+1,[&](float x,float y) {
        return canvas.edge(std::fabs(outer(x,y)+0.3f)-0.35f)*0.7f;
    },[](float,float,Rgb) {return Rgb{118,122,134};});
    // Top face, a little in from the skirt and lower down when held.
    const SDL_Rect face{cap.x+2,cap.y+1+int(sink),cap.w-4,cap.h-4};
    canvas.paint(face.x-1,face.y-1,face.x+face.w+1,face.y+face.h+1,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(face,corner*0.8f,x,y));
    },[&](float x,float y,Rgb) {
        const float t=clamp01((y-face.y)/face.h),side=std::fabs(x-face.x-face.w*0.5f)/(face.w*0.5f);
        const Rgb c=mix(colours.keyTop,colours.keyBottom,t)*(1-0.04f*side*side);
        return held ? c*0.8f : c;
    });
    // Fn wears a blue ring.
    if(std::strcmp(key.name,"fn")==0)
        canvas.paint(cap.x-2,cap.y-2,cap.x+cap.w+2,cap.y+cap.h+2,[&](float x,float y) {
            return canvas.edge(std::fabs(outer(x,y)-0.6f)-0.6f);
        },[&](float,float,Rgb) {return colours.plateBlue;});

    const Rgb ink=held ? zaurusGlow : colours.keysInk;
    const float cx=face.x+face.w*0.5f,cy=face.y+face.h*0.5f;
    auto fit=[&](const char* t,float size) {return std::min(size,(face.w-3)/std::max(1.f,zaurusTextWidth(t,1)));};
    if(*key.upper && zaurusLength(key.legend)>1) {
        // Comma and full stop: the shifted character at the top, the Japanese and Latin marks below.
        paintZaurusText(canvas,key.upper,cx,face.y+3,1.15f,ink);
        paintZaurusText(canvas,key.legend,cx,face.y+face.h-10.5f,1.3f,ink);
    } else if(*key.upper) {
        // Shifted character at the upper left, the main one lower right.
        const bool tall=face.h>24;
        paintZaurusText(canvas,key.upper,face.x+7,face.y+(tall ? 3.f : 2.5f),tall ? 1.15f : 0.95f,ink);
        paintZaurusText(canvas,key.legend,face.x+face.w-9,face.y+(tall ? 11.f : 8.f),tall ? 1.6f : 1.4f,ink);
    } else if(key.mark==ZaurusMark::enter) {
        paintZaurusText(canvas,key.legend,cx,face.y+3,fit(key.legend,1.15f),ink);
        canvas.paint(face.x,face.y,face.x+face.w,face.y+face.h,[&](float x,float y) {
            const float r=face.x+face.w-5,l=r-13,ay=face.y+face.h-6;
            float d=std::min(segment(x,y,r,ay-5,r,ay),segment(x,y,r,ay,l,ay));
            d=std::min({d,segment(x,y,l,ay,l+3.2f,ay-2.6f),segment(x,y,l,ay,l+3.2f,ay+2.6f)});
            return canvas.edge(d-0.75f);
        },[&](float,float,Rgb) {return ink;});
    } else if(key.mark==ZaurusMark::backspace) {
        paintZaurusText(canvas,key.legend,cx+5,cy-3.5f,1.15f,ink);
        canvas.paint(face.x,face.y,face.x+face.w,face.y+face.h,[&](float x,float y) {
            const float l=face.x+4,r=l+8;
            return canvas.edge(std::min(segment(x,y,l,cy,r,cy)-0.7f,
                                        polygon<3>(x,y,{{{l-1,cy},{l+3.5f,cy-3},{l+3.5f,cy+3}}})));
        },[&](float,float,Rgb) {return ink;});
    } else if(zaurusLength(key.legend)==1) {
        const float size=face.h>20 ? 2.f : 1.5f;
        paintZaurusText(canvas,key.legend,cx,cy-3*size,size,ink);
    } else if(std::strchr(key.legend,'\n')) {
        // Two short lines.
        const char* nl=std::strchr(key.legend,'\n');
        const std::string a(key.legend,nl),c(nl+1);
        const float size=std::min(fit(a.c_str(),0.95f),fit(c.c_str(),0.95f));
        paintZaurusText(canvas,a.c_str(),cx,cy-7.5f*size,size,ink);
        paintZaurusText(canvas,c.c_str(),cx,cy+1.5f*size,size,ink);
    } else if(*key.legend) {
        const float size=fit(key.legend,key.bounds.w>60 ? 1.35f : 1.15f);
        paintZaurusText(canvas,key.legend,cx,cy-3*size,size,ink);
    }
}

// Round app key with its label and glyph printed above, and the Fn layer's word below.
void paintZaurusAppKey(Canvas& canvas, const ZaurusKeyArt& key, bool held, const ZaurusColours& colours) {
    const SDL_Rect& b=key.bounds;
    const float cx=b.x+b.w*0.5f,cy=b.y+b.h*0.5f,r=b.w*0.5f;
    canvas.paint(cx-r-2,cy-r-2,cx+r+3,cy+r+4,[&](float x,float y) {
        return clamp01(1-(std::hypot(x-cx,y-cy-1.8f)-r)/2.4f)*0.3f;
    },[](float,float,Rgb) {return Rgb{90,94,104};});
    canvas.paint(cx-r-1,cy-r-1,cx+r+1,cy+r+1,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy)-r);},
                 [&](float,float y,Rgb) {return mix(Rgb{150,154,162},Rgb{108,112,122},clamp01((y-b.y)/b.h));});
    const float face=r-3;
    canvas.paint(cx-r,cy-r,cx+r,cy+r,[&](float x,float y) {return canvas.edge(std::hypot(x-cx,y-cy-(held ? 0.6f : 0))-face);},
                 [&](float x,float y,Rgb) {
        const float t=clamp01((y-cy+face)/(2*face)),hl=clamp01(1-std::hypot(x-cx+3,y-cy+4)/face);
        const Rgb c=mix(Rgb{238,240,243},Rgb{198,201,207},t)+Rgb{14,14,14}*hl;
        return held ? c*0.78f : c;
    });
    // Label and glyph above; Home's are white on a black tab.
    const bool home=key.mark==ZaurusMark::home;
    const float labelTop=b.y-31,glyphY=b.y-10;
    if(home) {
        const SDL_Rect tab{int(cx-14),int(labelTop-3),28,30};
        canvas.paint(tab.x-1,tab.y-1,tab.x+tab.w+1,tab.y+tab.h+1,[&](float x,float y) {
            return canvas.edge(deviceRoundedDistance(tab,2.5f,x,y));
        },[](float,float,Rgb) {return Rgb{24,26,32};});
    }
    const Rgb ink=held ? zaurusGlow : home ? Rgb{246,246,248} : colours.plateInk;
    paintZaurusText(canvas,key.legend,cx,labelTop,0.92f,ink);
    const float k=0.5f;
    canvas.paint(cx-7,glyphY-7,cx+7,glyphY+7,[&](float x,float y) {
        return canvas.edge(zaurusGlyph(key.mark,(x-cx)/k,(y-glyphY)/k)*k);
    },[&](float,float,Rgb) {return ink;});
    if(*key.blue)paintZaurusText(canvas,key.blue,cx,b.y+b.h+4,0.85f,colours.plateInk);
}

void paintZaurusKeyboard(Canvas& canvas, const ZaurusKeysHeld& held, const ZaurusColours& colours) {
    const float W=zaurusKeyboardWidth,H=zaurusKeyboardHeight;
    const auto& art=zaurusArt();
    // Brushed silver body, a slightly lighter plate inset from its edge, and two screws.
    canvas.paint(-1e5f,-1e5f,1e5f,1e5f,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float t=clamp01(y/H);
        return mix(colours.bodyTop,colours.bodyBottom,t)+Rgb{3,3,3}*std::sin(y*3.1f+std::sin(x*0.05f)*2.f);
    });
    const SDL_Rect plate{5,6,int(W)-10,int(H)-12};
    canvas.paint(0,0,W,H,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(plate,12,x,y));},
                 [&](float x,float y,Rgb) {
        const float t=clamp01((y-plate.y)/plate.h);
        return mix(colours.plateTop,colours.plateBottom,t)+Rgb{3,3,3}*std::sin(y*2.7f+std::sin(x*0.04f)*2.f);
    });
    canvas.paint(0,0,W,H,[&](float x,float y) {
        return canvas.edge(std::fabs(deviceRoundedDistance(plate,12,x,y)+0.6f)-0.5f)*0.6f;
    },[&](float,float y,Rgb) {return y<H*0.5f ? Rgb{150,154,162} : Rgb{246,247,250};});
    for(float sx : {15.f,W-15}) {
        canvas.paint(sx-4,H-23,sx+4,H-15,[&](float x,float y) {return canvas.edge(std::hypot(x-sx,y-H+19)-2.6f);},
                     [&](float x,float,Rgb) {return mix(Rgb{120,124,132},Rgb{220,222,226},clamp01((x-sx+2.6f)/5.2f));});
    }
    // The shadow of the hinge along the top edge.
    canvas.paint(0,0,W,4,[&](float,float y) {return clamp01(1-y/3.5f)*0.7f;},[](float,float,Rgb) {return Rgb{40,42,48};});

    // Chrome surround of the cursor ring running on round Cancel.
    const ZaurusKeyArt* ok=nullptr;const ZaurusKeyArt* cancel=nullptr;
    for(size_t i=0;i<art.count;++i) {
        if(art.keys[i].part!=ZaurusPart::keyboard)continue;
        if(art.keys[i].mark==ZaurusMark::ok)ok=&art.keys[i];
        if(art.keys[i].mark==ZaurusMark::cancel)cancel=&art.keys[i];
    }
    auto held_=[&](const ZaurusKeyArt* k) {return k && held.Held(size_t(k-art.keys));};
    if(ok && cancel) {
        const float px=ok->bounds.x+ok->bounds.w*0.5f,py=ok->bounds.y+ok->bounds.h*0.5f;
        const float qx=cancel->bounds.x+cancel->bounds.w*0.5f,qy=cancel->bounds.y+cancel->bounds.h*0.5f;
        const float R=56,rc=cancel->bounds.w*0.5f;
        auto surround=[&](float x,float y) {
            return gcSmoothMin(std::hypot(x-px,y-py)-R-4,std::hypot(x-qx,y-qy)-rc-5,9);
        };
        canvas.paint(qx-rc-12,py-R-12,px+R+12,py+R+12,[&](float x,float y) {return canvas.edge(surround(x,y));},
                     [&](float x,float y,Rgb) {
            // Polished: bright bands at the top left, dark at the bottom right.
            const float a=std::atan2(y-py,x-px);
            const float band=0.5f+0.5f*std::cos(a+2.3f);
            return mix(Rgb{92,96,106},Rgb{248,249,252},std::pow(band,0.8f))*(0.9f+0.1f*std::sin(y*0.8f));
        });
        canvas.paint(qx-rc-12,py-R-12,px+R+12,py+R+12,[&](float x,float y) {
            return canvas.edge(std::fabs(surround(x,y)+0.4f)-0.4f)*0.8f;
        },[](float,float,Rgb) {return Rgb{70,74,84};});
        // White ring, its held quarter darker, and the arrows on it.
        int quarter=-1;
        for(size_t i=0;i<art.count;++i) {
            const auto& k=art.keys[i];
            if(k.part==ZaurusPart::keyboard && k.mark>=ZaurusMark::up && k.mark<=ZaurusMark::right && held.Held(i))
                quarter=int(k.mark)-int(ZaurusMark::up);
        }
        auto inQuarter=[&](float x,float y,int q) {
            const float dx=x-px,dy=y-py;
            if(std::fabs(dx)>std::fabs(dy))return q==(dx<0 ? 2 : 3);
            return q==(dy<0 ? 0 : 1);
        };
        canvas.paint(px-R,py-R,px+R,py+R,[&](float x,float y) {return canvas.edge(std::hypot(x-px,y-py)-(R-1));},
                     [&](float x,float y,Rgb) {
            const float d=std::hypot(x-px,y-py)/R,t=clamp01((y-py+R)/(2*R));
            Rgb c=mix(Rgb{252,252,253},Rgb{220,223,228},t)*(1-0.06f*d*d);
            if(quarter>=0 && inQuarter(x,y,quarter))c=c*0.8f;
            return c;
        });
        for(int q=0;q<4;++q) {
            const float dx=q==2 ? -1.f : q==3 ? 1.f : 0.f,dy=q==0 ? -1.f : q==1 ? 1.f : 0.f;
            const float ax=px+dx*40,ay=py+dy*40;
            const Rgb c=q==quarter ? zaurusGlow : zaurusInk;
            canvas.paint(ax-6,ay-6,ax+6,ay+6,[&](float x,float y) {
                const float u=(x-ax)*dx+(y-ay)*dy,v=(x-ax)*dy-(y-ay)*dx;
                return canvas.edge(polygon<3>(u,v,{{{3.5f,0},{-2.5f,-3.8f},{-2.5f,3.8f}}}));
            },[&](float,float,Rgb) {return c;});
        }
        // Blue OK in the middle.
        const float r=21,s=held_(ok) ? 0.75f : 1.f;
        canvas.paint(px-r-2,py-r-2,px+r+2,py+r+2,[&](float x,float y) {return canvas.edge(std::hypot(x-px,y-py)-r);},
                     [&](float x,float y,Rgb) {
            const float t=clamp01((y-py+r)/(2*r)),hl=clamp01(1-std::hypot(x-px+6,y-py+8)/r);
            return (mix(Rgb{112,142,186},Rgb{64,92,140},t)+Rgb{40,40,40}*hl)*s;
        });
        paintZaurusText(canvas,"OK",px,py-4.2f,1.4f,held_(ok) ? zaurusGlow : Rgb{248,249,252});
        // Round Cancel with its cross, and its name printed over it.
        const float cr=rc-2,cs=held_(cancel) ? 0.78f : 1.f;
        canvas.paint(qx-cr-1,qy-cr-1,qx+cr+1,qy+cr+1,[&](float x,float y) {return canvas.edge(std::hypot(x-qx,y-qy)-cr);},
                     [&](float,float y,Rgb) {
            return mix(Rgb{252,252,253},Rgb{214,217,223},clamp01((y-qy+cr)/(2*cr)))*cs;
        });
        canvas.paint(qx-6,qy-6,qx+6,qy+6,[&](float x,float y) {
            return canvas.edge(std::min(segment(x,y,qx-3.6f,qy-3.6f,qx+3.6f,qy+3.6f),
                                        segment(x,y,qx+3.6f,qy-3.6f,qx-3.6f,qy+3.6f))-1.1f);
        },[&](float,float,Rgb) {return held_(cancel) ? zaurusGlow : zaurusInk;});
        paintZaurusText(canvas,cancel->legend,qx-4,qy-rc-14,0.88f,colours.plateInk);
    }
    for(size_t i=0;i<art.count;++i) {
        const auto& k=art.keys[i];
        if(k.part!=ZaurusPart::keyboard)continue;
        const bool down=held.Held(i);
        if(k.mark>=ZaurusMark::up && k.mark<=ZaurusMark::cancel)continue;
        if(k.mark>=ZaurusMark::calendar && k.mark<=ZaurusMark::menu) {paintZaurusAppKey(canvas,k,down,colours);continue;}
        paintZaurusCap(canvas,k,down,colours);
        // Blue legend on the plate above the key.
        if(*k.blue) {
            const float bx=k.bounds.x+k.bounds.w*0.5f,by=k.bounds.y-7.5f;
            const bool mark=std::strncmp(k.blue,"zoom",4)==0 || std::strcmp(k.blue,"dim+")==0 ||
                            std::strcmp(k.blue,"dim-")==0;
            if(mark)
                canvas.paint(bx-7,by-4,bx+7,by+9,[&](float x,float y) {
                    return canvas.edge(zaurusBlueMark(k.blue,(x-bx)*1.15f,(y-by-2.4f)*1.15f)/1.15f);
                },[&](float,float,Rgb) {return colours.plateBlue;});
            // The 0 key's A is the smaller one (half-width letters, against full-width on 9).
            else paintZaurusText(canvas,k.blue,bx,by,std::strcmp(k.name,"0")==0 ? 0.6f : 0.8f,colours.plateBlue);
        }
    }
    if (*colours.model) paintZaurusText(canvas, colours.model, W * 0.5f, H - 12, 0.85f, colours.plateInk);
}

// The bezel's hard icons: grey on black. Turned, the canvas is the strip beside the clamshell
// LCD, 64 wide and 480 tall, and the icons are drawn a quarter anticlockwise.
void paintZaurusIcons(Canvas& canvas, bool turned, const ZaurusKeysHeld& held) {
    const auto& art=zaurusArt();
    const float L=zaurusIconsLength,D=zaurusIconsDepth;
    // Strip units of a canvas point.
    auto strip=[&](float x,float y) {return turned ? std::pair<float,float>{L-y,x} : std::pair<float,float>{x,y};};
    canvas.paint(-1e5f,-1e5f,1e5f,1e5f,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float across=strip(x,y).second/D;
        return mix(Rgb{30,31,35},Rgb{18,19,22},across)+Rgb{2,2,2}*speckle(x,y);
    });
    for(size_t i=0;i<art.count;++i) {
        const auto& k=art.keys[i];
        if(k.part!=ZaurusPart::icons)continue;
        const float cx=k.bounds.x+k.bounds.w*0.5f,cy=k.bounds.y+k.bounds.h*0.5f;
        const bool down=held.Held(i);
        const float k1=0.95f;
        canvas.paint(-1e5f,-1e5f,1e5f,1e5f,[&](float x,float y) {
            const auto [sx,sy]=strip(x,y);
            if(std::fabs(sx-cx)>16 || std::fabs(sy-cy)>16)return 0.f;
            return canvas.edge(zaurusGlyph(k.mark,(sx-cx)/k1,(sy-cy)/k1)*k1);
        },[&](float,float,Rgb) {return down ? zaurusGlow : Rgb{146,148,154};});
    }
}

// The hinge edge in view style, left of the LCD, turned a quarter so it runs down the panel: pale
// silver plastic with a thin line where it meets the LCD. Along it from the top: the OK pill, the
// ridged jog roller in its slot, the Cancel pill, then Power, their names printed beside them.
constexpr float zaurusSideMid=22;

// Text reading up the panel, the tops of its capitals at x, centred on cy.
void paintZaurusSideText(Canvas& canvas, const char* text, float x, float cy, float size, Rgb colour) {
    canvas.turned=true;
    // Turned, text units (u,v) land at panel (v,-u), so the text centre u is -cy.
    paintZaurusText(canvas,text,-cy,x,size,colour);
    canvas.turned=false;
}

// Brightness of polished metal across a pill, t 0 to 1: a mirror of the room.
float zaurusChrome(float t) {
    static const float stops[][2]={{0,70},{0.08f,120},{0.2f,236},{0.32f,200},{0.42f,96},{0.52f,82},
                                   {0.64f,168},{0.78f,242},{0.88f,150},{1,56}};
    t=clamp01(t);
    for(size_t i=1;i<std::size(stops);++i)
        if(t<=stops[i][0]) {
            const float f=(t-stops[i-1][0])/(stops[i][0]-stops[i-1][0]);
            return stops[i-1][1]+(stops[i][1]-stops[i-1][1])*(f*f*(3-2*f));
        }
    return stops[std::size(stops)-1][1];
}

void paintZaurusSide(Canvas& canvas, const ZaurusKeysHeld& held, bool dark) {
    const auto& art=zaurusArt();
    const float L=704,mid=zaurusSideMid;
    const Rgb ink = dark ? Rgb{224,226,230} : Rgb{70,72,78};
    // The plastic face, rolling off at the outer edge and the two ends, and the line by the LCD.
    canvas.paint(-1e5f,-1e5f,1e5f,1e5f,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        const float across=clamp01(x/zaurusSideWidth);
        Rgb c=(dark ? mix(Rgb{64,67,74},Rgb{37,41,46},across) : mix(Rgb{222,224,228},Rgb{198,201,207},across))
              +Rgb{1.5f,1.5f,1.5f}*speckle(x*3,y*3);
        if(x<3)c=mix(Rgb{150,152,158},c,clamp01(x/3)*clamp01(x/3));
        c=mix(c,Rgb{150,152,158},clamp01(x-(zaurusSideWidth-1.2f)));
        const float end=std::min(y,L-y);
        if(end<4)c=c*(0.72f+0.28f*clamp01(end/4));
        return c;
    });

    const ZaurusKeyArt* up=nullptr;const ZaurusKeyArt* down=nullptr;
    for(size_t i=0;i<art.count;++i) {
        const auto& k=art.keys[i];
        if(k.part!=ZaurusPart::side)continue;
        if(k.mark==ZaurusMark::jogUp) {up=&k;continue;}
        if(k.mark==ZaurusMark::jogDown) {down=&k;continue;}
        // A small silver pill in a shallow oval recess, the hit area round it larger than the pill.
        const SDL_Rect& r=k.bounds;
        const bool h=held.Held(i);
        const float cy=r.y+r.h*0.5f;
        const SDL_Rect pill{int(mid-6.5f),int(cy-13),13,26};
        const SDL_Rect well{pill.x-3,pill.y-3,pill.w+6,pill.h+6};
        canvas.paint(well.x-1,well.y-1,well.x+well.w+1,well.y+well.h+1,[&](float x,float y) {
            return canvas.edge(deviceRoundedDistance(well,well.w*0.5f,x,y));
        },[&](float x,float y,Rgb p) {
            // Shaded on the side away from the light, lit along the far rim.
            const float d=-deviceRoundedDistance(well,well.w*0.5f,x,y);
            const float lit=clamp01((x-mid)/8)*clamp01(1-d/1.5f);
            return mix(p*0.86f,Rgb{238,240,244},lit*0.7f);
        });
        auto dp=[&](float x,float y) {return deviceRoundedDistance(pill,6.5f,x,y);};
        canvas.paint(pill.x-1,pill.y-1,pill.x+pill.w+1,pill.y+pill.h+1,[&](float x,float y) {return canvas.edge(dp(x,y)-0.6f);},
                     [&](float x,float y,Rgb) {
            const float d=-dp(x,y);
            if(d<0.5f)return Rgb{84,86,92};
            const float across=(x-pill.x)/pill.w;
            // Polished: a bright band, a dark middle, a lit far rim.
            float v=zaurusChrome(0.12f+across*0.8f)*0.85f+20;
            // A glint near the top end, the edge rolling off.
            const float glint=std::exp(-(std::pow(x-(pill.x+4.5f),2.f)+std::pow(y-(pill.y+6.5f),2.f))/5);
            v=v*(0.8f+0.2f*clamp01(d/2.5f))+70*glint;
            if(h)v*=0.68f;
            return Rgb{v,v,v*1.02f};
        });
        paintZaurusSideText(canvas,k.legend,mid+9.5f,cy,0.8f,h ? zaurusGlow : ink);
    }
    if(up && down) {
        // The roller sits across the edge in a dark slot and turns up and down the panel.
        const bool hu=held.Held(size_t(up-art.keys)),hd=held.Held(size_t(down-art.keys));
        const float split=float(down->bounds.y),cy=split;
        const SDL_Rect slot{int(mid-9),int(cy-32),18,64};
        canvas.paint(slot.x-2,slot.y-2,slot.x+slot.w+2,slot.y+slot.h+2,[&](float x,float y) {
            return canvas.edge(deviceRoundedDistance(slot,6,x,y)-1.2f);
        },[&](float x,float,Rgb p) {return mix(p*0.8f,Rgb{240,242,246},clamp01((x-mid)/9)*0.6f);});
        canvas.paint(slot.x,slot.y,slot.x+slot.w,slot.y+slot.h,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(slot,6,x,y));},
                     [&](float x,float y,Rgb) {
            const float inside=clamp01((-deviceRoundedDistance(slot,6,x,y))/2.5f);
            Rgb c=Rgb{26,27,31}*(0.7f+0.3f*inside);
            // The roller: a cylinder seen side on, its ridges bunching towards the ends.
            const float rx=std::fabs(x-mid),ry=(y-cy)/29;
            if(rx<6.5f && std::fabs(ry)<1) {
                const float a=std::asin(ry),shade=std::cos(a);
                const float phase=(hu ? 0.5f : hd ? -0.5f : 0);
                const float ridge=0.5f+0.5f*std::cos((a*9+phase)*3.14159265f);
                float v=(46+120*shade*shade)*(0.55f+0.45f*ridge)*(0.85f+0.15f*clamp01((6.5f-rx)/2));
                if((hu && y<split) || (hd && y>=split))v*=0.62f;
                c=Rgb{v,v,v*1.04f};
            }
            return c;
        });
        // Small printed carets beyond each end of the slot.
        for(int part : {0,1}) {
            const float py=part ? slot.y+slot.h+7.f : slot.y-7.f,dir=part ? 1.f : -1.f;
            const bool h=part ? hd : hu;
            canvas.paint(mid-5,py-4,mid+5,py+4,[&](float x,float y) {
                return canvas.edge(std::min(segment(x,y,mid-3.5f,py-dir*1.8f,mid,py+dir*1.8f),
                                            segment(x,y,mid+3.5f,py-dir*1.8f,mid,py+dir*1.8f))-0.55f);
            },[&](float,float,Rgb) {return h ? zaurusGlow : Rgb{120,122,128};});
        }
    }
}

// Psion Revo family: a dark graphite body, pale blue-grey keys with dark grey legends (shifted
// above, Fn below), and a pale glass touch panel with grey line icons and a yellow System box.
// The Mako's body is a lighter charcoal. No logos or names: the badge is a plain plate.
const Rgb revoInk{58,62,68},revoGlow{226,146,44};

struct RevoBodyLook { Rgb top, bottom; };
RevoBodyLook revoBodyLook(RevoVariant variant) {
    if(variant==RevoVariant::mako)return {{84,86,90},{54,55,59}};
    return {{50,52,60},{28,29,35}};
}

// The stroke font's cell, with four symbols it lacks drawn the same way.
Tg50Glyph parseRevoGlyph(const char* p) {
    Tg50Glyph g{{},0,3};
    float minX=1e9f,maxX=-1e9f,px=0,py=0;bool first=true;
    while(*p) {
        char* end;
        const float x=std::strtof(p,&end);p=end+1;
        const float y=std::strtof(p,&end);p=end;
        if(!first)g.segments.push_back({px,py,x,y});
        minX=std::min(minX,x);maxX=std::max(maxX,x);
        px=x;py=y;first=false;
        if(*p=='|')first=true;
        if(*p)++p;
    }
    g.left=minX;g.advance=maxX-minX+1.8f;
    return g;
}
const Tg50Glyph* revoSymbol(const char*& c) {
    // UTF-8 pound, euro, times and divide.
    static const Tg50Glyph pound=parseRevoGlyph("3.6,0.8 3,0 2,0 1.2,0.8 1.2,6|0,3 2.6,3|0,6 4,6");
    static const Tg50Glyph euro=parseRevoGlyph("4,0.6 3.2,0 1.8,0 1,1 1,5 1.8,6 3.2,6 4,5.4|0,2.4 2.8,2.4|0,3.6 2.8,3.6");
    static const Tg50Glyph times=parseRevoGlyph("0.6,1.6 3.4,4.4|3.4,1.6 0.6,4.4");
    static const Tg50Glyph divide=parseRevoGlyph("0,3 4,3|2,1.3 2,1.5|2,4.5 2,4.7");
    const auto* u=reinterpret_cast<const unsigned char*>(c);
    if(u[0]==0xc2 && u[1]==0xa3) {c+=2;return &pound;}
    if(u[0]==0xc3 && u[1]==0x97) {c+=2;return &times;}
    if(u[0]==0xc3 && u[1]==0xb7) {c+=2;return &divide;}
    if(u[0]==0xe2 && u[1]==0x82 && u[2]==0xac) {c+=3;return &euro;}
    return nullptr;
}
template <class Each>
void revoGlyphs(const char* text, Each each) {
    for(const char* c=text;*c;) {
        if(const Tg50Glyph* g=revoSymbol(c)) {each(*g);continue;}
        each(tg50Glyph(*c++));
    }
}
float revoTextWidth(const char* text, float size) {
    float total=0;
    revoGlyphs(text,[&](const Tg50Glyph& g) {total+=g.advance;});
    return (total-1.8f)*size;
}
// Centred on x like tg50TextDistance, cap height from y 0 to 6*size.
float revoTextDistance(const char* text, float x, float y, float size) {
    float pen=-revoTextWidth(text,size)*0.5f,d=1e9f;
    revoGlyphs(text,[&](const Tg50Glyph& g) {
        const float gx=(x-pen)/size+g.left;
        for(const auto& s:g.segments)d=std::min(d,segment(gx,y/size,s[0],s[1],s[2],s[3]));
        pen+=g.advance*size;
    });
    return d*size;
}
void paintRevoText(Canvas& canvas, const char* text, float cx, float top, float size, Rgb colour) {
    if(!*text)return;
    const float w=revoTextWidth(text,size),weight=std::max(0.36f,0.36f*size+0.1f);
    canvas.paint(cx-w*0.5f-3,top-2*size-1,cx+w*0.5f+3,top+8*size+1,[&](float x,float y) {
        return canvas.edge(revoTextDistance(text,x-cx,y-top,size)-weight);
    },[&](float,float,Rgb) {return colour;});
}

// Contrast down or up: a half-filled circle and a minus or plus, about 9 units wide, centred.
float revoContrastMark(bool up, float x, float y) {
    const float cx=-2.2f;
    float d=std::fabs(std::hypot(x-cx,y)-1.9f)-0.4f;
    d=std::min(d,std::max(std::hypot(x-cx,y)-1.9f,x-cx));
    d=std::min(d,segment(x,y,1.6f,0,4.4f,0)-0.42f);
    if(up)d=std::min(d,segment(x,y,3,-1.4f,3,1.4f)-0.42f);
    return d;
}

// Outline triangle pointing up, down, left or right, about 9 units across, centred.
float revoArrowMark(RevoMark mark, float x, float y) {
    float u=x,v=y;
    if(mark==RevoMark::down)v=-y;
    if(mark==RevoMark::left) {u=y;v=x;}
    if(mark==RevoMark::right) {u=y;v=-x;}
    const float t=polygon<3>(u,v,{{{0,-3.6f},{4.2f,3.2f},{-4.2f,3.2f}}});
    return std::fabs(t)-0.45f;
}

void paintRevoKey(Canvas& canvas, const RevoKeyArt& key, bool held) {
    const SDL_Rect& b=key.bounds;
    const SDL_Rect cap{b.x+2,b.y+2,b.w-4,b.h-4};
    const bool enter=key.lower.w>0;
    // The lower half reaches well up into the upper one so the two faces join.
    const SDL_Rect low{key.lower.x+2,key.lower.y-10,key.lower.w-4,key.lower.h+8};
    auto outer=[&](float x,float y) {
        const float d=deviceRoundedDistance(cap,3.5f,x,y);
        return enter ? gcSmoothMin(d,deviceRoundedDistance(low,3.5f,x,y),0.8f) : d;
    };
    const float sink=held ? 1.f : 0;
    const float bottom=float(enter ? low.y+low.h : cap.y+cap.h);
    // Shadow in the well, then the skirt and the top face inset from it.
    canvas.paint(cap.x-2,cap.y,cap.x+cap.w+2,bottom+3,[&](float x,float y) {
        return clamp01(1-outer(x,y-1.5f)/2.f)*(held ? 0.15f : 0.4f);
    },[](float,float,Rgb) {return Rgb{8,9,12};});
    canvas.paint(cap.x-1,cap.y-1,cap.x+cap.w+1,bottom+1,[&](float x,float y) {return canvas.edge(outer(x,y));},
                 [&](float,float y,Rgb) {
        const Rgb c=mix(Rgb{204,212,216},Rgb{140,148,154},clamp01((y-cap.y)/(bottom-cap.y)));
        return held ? c*0.8f : c;
    });
    auto face=[&](float x,float y) {return outer(x,y-0.6f-sink*0.6f)+2.2f;};
    canvas.paint(cap.x,cap.y,cap.x+cap.w,bottom,[&](float x,float y) {return canvas.edge(face(x,y));},
                 [&](float x,float y,Rgb) {
        const float t=clamp01((y-cap.y)/(bottom-cap.y)),side=std::fabs(x-cap.x-cap.w*0.5f)/(cap.w*0.5f);
        const Rgb c=mix(Rgb{214,222,226},Rgb{192,200,205},t)*(1-0.03f*side*side)+Rgb{2,2,2}*speckle(x,y);
        return held ? c*0.78f : c;
    });

    const Rgb ink=held ? revoGlow : revoInk;
    const float cx=cap.x+cap.w*0.5f,top=cap.y+1.5f+sink;
    auto fit=[&](const char* t,float size) {return std::min(size,(cap.w-6)/std::max(1.f,revoTextWidth(t,1)));};
    auto shape=[&](float sx,float sy,float scale,auto distance) {
        canvas.paint(sx-7,sy-6,sx+7,sy+6,[&](float x,float y) {
            return canvas.edge(distance((x-sx)/scale,(y-sy)/scale)*scale);
        },[&](float,float,Rgb) {return ink;});
    };
    // Fn legend under the main one: a word, a symbol or a contrast mark.
    auto fnLegend=[&](float y) {
        if(!*key.fn)return;
        if(std::strncmp(key.fn,"contrast",8)==0) {
            const bool up=key.fn[8]=='+';
            shape(cx,y+2.4f,0.85f,[&](float x,float yy) {return revoContrastMark(up,x,yy);});
        } else if(const char* nl=std::strchr(key.fn,'\n')) {
            const std::string a(key.fn,nl),c(nl+1);
            paintRevoText(canvas,a.c_str(),cx,y-2.2f,0.62f,ink);
            paintRevoText(canvas,c.c_str(),cx,y+3.6f,0.62f,ink);
        } else {
            const bool word=std::strlen(key.fn)>1;
            paintRevoText(canvas,key.fn,cx,y,word ? fit(key.fn,0.66f) : 0.8f,ink);
        }
    };
    const float fnY=cap.y+cap.h-8.5f+sink;
    switch(key.mark) {
        case RevoMark::up: case RevoMark::down: case RevoMark::left: case RevoMark::right:
            shape(cx,top+7,1.f,[&](float x,float y) {return revoArrowMark(key.mark,x,y);});
            fnLegend(fnY);
            return;
        case RevoMark::enter: {
            paintRevoText(canvas,key.legend,cx,top+1,fit(key.legend,0.78f),ink);
            // The return arrow runs down into the lower half and points left.
            const float ax=low.x+low.w-7.f,ay=low.y+low.h-8.f+sink;
            canvas.paint(low.x,cap.y+cap.h-10,low.x+low.w,low.y+low.h,[&](float x,float y) {
                float d=std::min(segment(x,y,ax,cap.y+cap.h-6.f,ax,ay),segment(x,y,ax,ay,ax-12,ay));
                d=std::min({d,segment(x,y,ax-12,ay,ax-9,ay-2.4f),segment(x,y,ax-12,ay,ax-9,ay+2.4f)});
                return canvas.edge(d-0.5f);
            },[&](float,float,Rgb) {return ink;});
            return;
        }
        case RevoMark::del:
            paintRevoText(canvas,key.legend,cx,top+1,0.78f,ink);
            canvas.paint(cx-9,fnY-3,cx+9,fnY+6,[&](float x,float y) {
                const float ay=fnY+2;
                return canvas.edge(std::min({segment(x,y,cx-7,ay,cx+7,ay),segment(x,y,cx-7,ay,cx-4,ay-2.2f),
                                             segment(x,y,cx-7,ay,cx-4,ay+2.2f)})-0.5f);
            },[&](float,float,Rgb) {return ink;});
            return;
        case RevoMark::fn:
            paintRevoText(canvas,key.legend,cx,top+1,0.78f,ink);
            // An outline triangle pointing down over a bar.
            canvas.paint(cx-10,fnY-6,cx+10,fnY+7,[&](float x,float y) {
                const float t=std::fabs(polygon<3>(x-cx,y-fnY,{{{-6,-3.5f},{6,-3.5f},{0,1.8f}}}))-0.45f;
                return canvas.edge(std::min(t,std::fabs(box(x-cx,y-fnY,-7,3.2f,7,5.2f))-0.4f));
            },[&](float,float,Rgb) {return ink;});
            return;
        default: break;
    }
    const bool single=revoTextWidth(key.legend,1)<5;
    if(*key.upper) {
        // Number row and punctuation: shifted above, main in the middle, Fn below.
        paintRevoText(canvas,key.upper,cx,top,0.8f,ink);
        paintRevoText(canvas,key.legend,cx,top+8.5f,0.9f,ink);
        fnLegend(fnY+1);
    } else if(single && *key.legend) {
        // A letter, large and a little high, its Fn symbol under it.
        paintRevoText(canvas,key.legend,cx,top+(*key.fn ? 1.5f : 4.5f),1.45f,ink);
        fnLegend(fnY+1);
    } else if(*key.legend) {
        paintRevoText(canvas,key.legend,cx,top+1,fit(key.legend,0.78f),ink);
        fnLegend(fnY);
    }
}

void paintRevoBody(Canvas& canvas, const RevoBodyLook& look, float W, float H, float topRound, float bottomRound) {
    const SDL_Rect r{0,0,int(W),int(H)};
    canvas.paint(0,0,W,H,[&](float x,float y) {
        const float corner=y<H*0.5f ? topRound : bottomRound;
        return canvas.edge(deviceRoundedDistance(r,corner,x,y));
    },[&](float x,float y,Rgb) {
        const float t=clamp01(y/H),side=std::fabs(x-W*0.5f)/(W*0.5f);
        return mix(look.top,look.bottom,t)*(1-0.12f*side*side)+Rgb{3,3,3}*speckle(x*0.6f,y*0.6f);
    });
}

void paintRevoKeyboard(Canvas& canvas, RevoVariant variant, const RevoArt& art, const RevoKeysHeld& held, bool charge) {
    const float W=revoBodyWidth,H=revoKeyboardHeight;
    paintRevoBody(canvas,revoBodyLook(variant),W,H,2,14);
    // The lid's hinge shadow along the top, and a dark well round the keys.
    canvas.paint(0,0,W,6,[&](float,float y) {return clamp01(1-y/5.f)*0.75f;},[](float,float,Rgb) {return Rgb{8,8,10};});
    const SDL_Rect well{8,7,int(W)-16,int(H)-15};
    canvas.paint(0,0,W,H,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(well,6,x,y));},
                 [&](float,float y,Rgb) {return mix(Rgb{20,21,25},Rgb{30,31,36},clamp01(y/H));});
    canvas.paint(0,0,W,H,[&](float x,float y) {
        return canvas.edge(std::fabs(deviceRoundedDistance(well,6,x,y)-0.8f)-0.5f)*clamp01((y-H*0.3f)/H)*0.6f;
    },[](float,float,Rgb) {return Rgb{110,114,124};});
    // Charge light: a dark slot, red with a glow while charging.
    const auto& l=revoChargeLight;
    const float lx=l.x+l.w*0.5f,ly=l.y+l.h*0.5f;
    canvas.paint(l.x-1,l.y-1,l.x+l.w+1,l.y+l.h+1,[&](float x,float y) {return canvas.edge(deviceRoundedDistance(l,2.5f,x,y));},
                 [](float,float,Rgb) {return Rgb{60,62,68};});
    const SDL_Rect lens{l.x+2,l.y+2,l.w-4,l.h-4};
    canvas.paint(lens.x-1,lens.y-1,lens.x+lens.w+1,lens.y+lens.h+1,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(lens,1.5f,x,y));
    },[&](float x,float y,Rgb) {
        if(!charge)return mix(Rgb{34,20,22},Rgb{14,10,12},clamp01((y-lens.y)/lens.h));
        const float hot=clamp01(1-std::hypot((x-lx)*1.6f,(y-ly)*0.6f)/6.f);
        return mix(Rgb{200,24,20},Rgb{255,170,150},hot*hot);
    });
    if(charge)
        canvas.paint(l.x-8,l.y-8,l.x+l.w+8,l.y+l.h+8,[&](float x,float y) {
            return clamp01(1-(deviceRoundedDistance(l,2.5f,x,y))/7.f)*0.35f*(deviceRoundedDistance(l,2.5f,x,y)>0);
        },[](float,float,Rgb) {return Rgb{230,40,30};});
    for(size_t i=0;i<art.count;++i)
        if(art.keys[i].part==RevoPart::keyboard)paintRevoKey(canvas,art.keys[i],held.Held(i));
}

// Line icons of the icon bar, about 24 units across, centred.
float revoIcon(RevoMark mark, float x, float y) {
    const float line=0.85f;
    auto rect=[&](float x0,float y0,float x1,float y1) {return std::fabs(box(x,y,x0,y0,x1,y1))-line;};
    switch(mark) {
        case RevoMark::menu: {
            // A dropped-down menu with three items, the top one picked.
            float d=std::min(rect(-9,-6,7,9),box(x,y,-9,-9,7,-5.5f));
            for(float r:{-2.f,1.6f,5.2f})d=std::min(d,segment(x,y,-6,r,4,r)-0.6f);
            return std::min(d,polygon<3>(x,y,{{{3,-2.6f},{10,2},{6.4f,2.4f}}}));
        }
        case RevoMark::clipboard: {
            float d=std::min(rect(-8,-7,6,10),box(x,y,-4,-9.5f,2,-5.5f));
            // Scissors over its lower right corner.
            d=std::min({d,ring(x,y,4,8,2)-line*0.7f,ring(x,y,9,6,2)-line*0.7f});
            return std::min({d,segment(x,y,5.4f,6.6f,10,-1)-line*0.8f,segment(x,y,7.6f,5,2,-1)-line*0.8f});
        }
        case RevoMark::infrared: {
            // A small clamshell beaming from its end.
            float d=std::min(rect(-10,2,3,8),segment(x,y,-10,2,-6,-5)-line);
            d=std::min(d,segment(x,y,-6,-5,3,2)-line);
            for(float r:{4.f,7.f,10.f})d=std::min(d,arc(x,y,3,2,r,degrees(-80),degrees(-10))-line*0.8f);
            return d;
        }
        case RevoMark::zoomIn: case RevoMark::zoomOut: {
            float d=std::min(ring(x,y,2,-2,6.5f)-line,segment(x,y,-2.6f,2.6f,-9,9)-1.6f);
            d=std::min(d,segment(x,y,-1.4f,-2,5.4f,-2)-line);
            if(mark==RevoMark::zoomIn)d=std::min(d,segment(x,y,2,-5.4f,2,1.4f)-line);
            return d;
        }
        case RevoMark::system: {
            // A swirl with three strokes flying off it.
            float d=arc(x,y,-1,3,6,degrees(-200),degrees(80))-line;
            d=std::min(d,arc(x,y,0,3,2.6f,degrees(-180),degrees(140))-line);
            for(int i=0;i<3;++i)d=std::min(d,segment(x,y,2.f+i*3.f,-4.f-i*0.6f,4.f+i*3.4f,-9.f+i*0.4f)-line*0.8f);
            return d;
        }
        case RevoMark::contacts: {
            // A card file: a box with cards standing in it.
            float d=std::min(rect(-10,1,10,9),segment(x,y,-4,1,-4,-8)-line);
            d=std::min({d,segment(x,y,-4,-8,6,-8)-line,segment(x,y,6,-8,6,1)-line,segment(x,y,-7,1,-7,-5)-line,
                        segment(x,y,-7,-5,-4,-5)-line});
            return std::min(d,segment(x,y,-1,-4,3,-4)-0.6f);
        }
        case RevoMark::agenda: {
            const float l=polygon<4>(x,y,{{{-0.6f,-5},{-10,-7.5f},{-10,6},{-0.6f,8.5f}}});
            const float r=polygon<4>(x,y,{{{0.6f,-5},{10,-7.5f},{10,6},{0.6f,8.5f}}});
            float d=std::min(std::fabs(l),std::fabs(r))-line;
            for(float k:{-2.f,1.f,4.f})d=std::min({d,segment(x,y,-8,k-1.5f,-3,k-0.5f)-0.5f,segment(x,y,3,k-0.5f,8,k-1.5f)-0.5f});
            return d;
        }
        case RevoMark::email: {
            float d=std::min(rect(-10,-3,6,8),segment(x,y,-10,-3,-2,3)-line);
            d=std::min(d,segment(x,y,6,-3,-2,3)-line);
            // A small globe behind the envelope's corner.
            const float g=std::fabs(std::hypot(x-6,y+5)-4.5f)-line*0.8f;
            return std::min(d,std::max(g,-box(x,y,-10.5f,-3.5f,6.5f,8.5f)));
        }
        case RevoMark::phone: {
            float d=std::min(std::fabs(deviceRoundedDistance(SDL_Rect{-4,-6,9,17},2,x,y))-line,segment(x,y,3,-6,3,-10)-line);
            d=std::min(d,std::fabs(box(x,y,-2,-4,3,0))-0.5f);
            for(int i=0;i<3;++i)for(int j=0;j<3;++j)d=std::min(d,std::hypot(x+1.f-j*2.f,y-2.5f-i*2.5f)-0.7f);
            return d;
        }
        case RevoMark::time: {
            // A globe with clock hands.
            float d=std::fabs(std::hypot(x,y)-9)-line;
            d=std::min(d,std::fabs(std::hypot(x/4.f,y/9.f)-1)*4.f-line*0.7f);
            d=std::min(d,segment(x,y,-9,0,9,0)-line*0.7f);
            return std::min({d,segment(x,y,0,0,5,-5)-1.1f,segment(x,y,0,0,0,-7)-1.1f});
        }
        case RevoMark::calc: {
            float d=std::min(rect(-7,-9,7,9),std::fabs(box(x,y,-4.5f,-6.5f,4.5f,-2.5f))-0.5f);
            for(int i=0;i<3;++i)for(int j=0;j<3;++j)d=std::min(d,box(x,y,-4.6f+j*3.6f,0.f+i*2.8f,-2.6f+j*3.6f,1.6f+i*2.8f));
            return d;
        }
        case RevoMark::jotter: {
            float d=rect(-9,-8,4,9);
            for(float k:{-4.f,-0.5f,3.f})d=std::min(d,segment(x,y,-6.5f,k,1.5f,k)-0.5f);
            // A pencil laid across it.
            d=std::min(d,segment(x,y,-1,6,9,-6)-1.4f);
            return std::min(d,std::fabs(segment(x,y,-1,6,9,-6)-1.4f)-0.4f);
        }
        case RevoMark::extras: {
            float d=1e9f;
            for(int i=0;i<3;++i) {
                const float o=i*3.f;
                d=std::min({d,rect(-9+o,-4+o*0.6f,5+o,6+o*0.6f),box(x,y,-9+o,-6+o*0.6f,-4+o,-4+o*0.6f)});
            }
            return d;
        }
        default: return 1e9f;
    }
}

void paintRevoLid(Canvas& canvas, RevoVariant variant, const RevoArt& art, const RevoKeysHeld& held, bool keyboardBelow) {
    const float W=revoBodyWidth,H=revoLidHeight;
    const RevoBodyLook look=revoBodyLook(variant);
    paintRevoBody(canvas,look,W,H,14,keyboardBelow ? 2.f : 14.f);
    const float px=revoPanelX,py=revoPanelY,pw=revoDigitiserWidth,ph=revoDigitiserHeight;
    // The glass: the touch panel, the strip of printed names under it, and a dark rim round both.
    const SDL_Rect glass{int(px)-3,int(py)-3,int(pw)+6,int(ph)+16+6};
    canvas.paint(glass.x-2,glass.y-2,glass.x+glass.w+2,glass.y+glass.h+2,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(glass,3,x,y));
    },[](float,float,Rgb) {return Rgb{14,15,18};});
    canvas.paint(px,py,px+pw,py+ph,[](float,float) {return 1.f;},[&](float x,float y,Rgb) {
        return mix(Rgb{214,220,212},Rgb{198,206,198},clamp01((y-py)/ph))+Rgb{2,2,2}*speckle(x,y);
    });
    canvas.paint(px,py+ph,px+pw,py+ph+16,[](float,float) {return 1.f;},[](float,float,Rgb) {return Rgb{194,198,204};});
    // LCD area, covered by the guest picture when running.
    const float lx=px+revoLcdX,ly=py+revoLcdY;
    canvas.paint(lx-1,ly-1,lx+481,ly+161,[&](float x,float y) {return canvas.edge(std::fabs(box(x,y,lx-0.6f,ly-0.6f,lx+480.6f,ly+160.6f))-0.5f);},
                 [](float,float,Rgb) {return Rgb{150,156,148};});
    canvas.paint(lx,ly,lx+480,ly+160,[](float,float) {return 1.f;},[](float,float,Rgb) {return Rgb{178,186,170};});
    // Icons: the System box is yellow; a held icon goes dark with an amber glyph.
    for(size_t i=0;i<art.count;++i) {
        const auto& k=art.keys[i];
        if(k.part!=RevoPart::silkscreen)continue;
        const bool down=held.Held(i);
        const float x0=px+k.bounds.x,y0=py+k.bounds.y,x1=x0+k.bounds.w,y1=y0+k.bounds.h;
        if(k.mark==RevoMark::system || down)
            canvas.paint(x0,y0,x1,y1,[](float,float) {return 1.f;},[&](float,float,Rgb) {
                return down ? Rgb{96,100,96} : Rgb{226,220,128};
            });
        const float cx=(x0+x1)*0.5f,cy=(y0+y1)*0.5f;
        const float s=k.bounds.w>50 ? 1.15f : std::min(1.f,(k.bounds.h-1)/27.f);
        canvas.paint(cx-14*s,cy-13*s,cx+14*s,cy+13*s,[&](float x,float y) {
            return canvas.edge(revoIcon(k.mark,(x-cx)/s,(y-cy)/s)*s);
        },[&](float,float,Rgb) {return down ? revoGlow : Rgb{72,78,76};});
        if(k.bounds.y>=revoLcdY+160) {
            const float ty=py+ph+4.5f;
            const bool extras=k.mark==RevoMark::extras;
            const float tw=revoTextWidth(k.legend,0.95f),tx=extras ? cx-4 : cx;
            paintRevoText(canvas,k.legend,tx,ty,0.95f,down ? Rgb{150,80,10} : Rgb{40,44,52});
            if(extras)
                canvas.paint(tx+tw*0.5f+1,ty-1,tx+tw*0.5f+10,ty+7,[&](float x,float y) {
                    const float ax=tx+tw*0.5f+5.5f,ay=ty+3;
                    return canvas.edge(std::fabs(polygon<3>(x-ax,y-ay,{{{0,-3},{3.4f,2.8f},{-3.4f,2.8f}}}))-0.4f);
                },[&](float,float,Rgb) {return down ? Rgb{150,80,10} : Rgb{40,44,52};});
        }
    }
    // Thin printed lines between the LCD and the icon bar.
    canvas.paint(px,py,px+pw,py+ph,[&](float x,float y) {
        const float v=std::fabs(x-lx+2.5f),h=std::fabs(y-(py+revoLcdY+162.5f));
        const float d=std::min(y<=py+revoLcdY+162.5f ? v : 1e9f,h);
        return canvas.edge(d-0.35f)*0.7f;
    },[](float,float,Rgb) {return Rgb{120,128,124};});
    // A plain badge plate centred over the glass; the Mako's is wider. The Revo Plus and the
    // Mako have their 16 MB printed at the upper left.
    const float bw=variant==RevoVariant::mako ? 54.f : 34.f,bx=W*0.5f-bw*0.5f;
    const SDL_Rect badge{int(bx),2,int(bw),7};
    canvas.paint(badge.x-1,badge.y-1,badge.x+badge.w+1,badge.y+badge.h+1,[&](float x,float y) {
        return canvas.edge(deviceRoundedDistance(badge,1.5f,x,y));
    },[](float,float y,Rgb) {return mix(Rgb{236,238,240},Rgb{186,190,196},clamp01((y-2)/7));});
    if(variant==RevoVariant::revoPlus || variant==RevoVariant::mako)
        paintRevoText(canvas,"16MB",36,3.5f,0.75f,Rgb{170,174,182});
    // The hinge along the bottom when the keyboard is below.
    if(keyboardBelow)
        canvas.paint(0,H-5,W,H,[&](float,float y) {return clamp01((y-(H-5))/4.f)*0.6f;},[](float,float,Rgb) {return Rgb{10,10,12};});
}
}  // namespace

void drawDeviceLamp(SDL_Renderer* renderer, int x, int y, uint8_t colour) {
    constexpr int size = 16;
    Canvas canvas(size, size, 1);
    Uint8 red = 0, green = 0, blue = 0, alpha = 0;
    SDL_GetRenderDrawColor(renderer, &red, &green, &blue, &alpha);
    std::fill(canvas.pixels.begin(), canvas.pixels.end(), Rgb{float(red), float(green), float(blue)});
    paintLedLamp(canvas, size / 2, size / 2, colour, 1);
    if (auto* texture = canvasTexture(renderer, canvas)) {
        const SDL_Rect dest{x, y, size, size};
        SDL_RenderCopy(renderer, texture, nullptr, &dest);
        SDL_DestroyTexture(texture);
    }
}

void drawDeviceControls(SDL_Renderer* renderer, const DeviceControlProfile& profile,
                        int width, int height, float scale, DeviceKeyMask pressed,
                        const DeviceControlView& view, DeviceStick stick) {
    if(!profile.count || !deviceControlsUnits(profile,view))return;
    // The canvas is in strip units, scale/unit device pixels each; the side tab widens it.
    const int u=profile.unit;
    const DeviceControlTransform transform(profile,width,view);
    const bool tg50=profile.style==DeviceControlStyle::tg50;
    // The TG50 and Zodiac strips, and any strip with its side tab left of the keyboard, scale to the
    // window; the canvas stays in strip units.
    const bool scaled=tg50 || profile.style==DeviceControlStyle::zodiac || deviceSideTabBelowScreen(profile,view);
    // Beside the buttons the strip is drawn at its scale right of the side tab, from screenHeight+top.
    const bool beside=deviceSideTabBesideButtons(profile,view);
    Canvas canvas(scaled || beside ? profile.width : deviceControlsWidth(profile,width,view)*u,
                  deviceControlsUnits(profile,view),scale*transform.scale);
    // Allocate the same integer device rectangle as the cached renderer target.
    if(scaled) {
        canvas.w=int(deviceControlsWidth(profile,width,view)*scale);
        canvas.h=int(deviceControlsHeight(profile,width,view)*scale);
        canvas.pixels.resize(size_t(canvas.w)*canvas.h);
    }
    const int stripX=beside ? int(std::lround(transform.left*scale)) : 0;
    if(beside) {
        canvas.w=int(width*scale)-stripX;
        canvas.h=int((deviceControlsHeight(profile,width,view)-transform.top)*scale);
        canvas.pixels.resize(size_t(canvas.w)*canvas.h);
    }
    canvas.originX=scaled ? transform.left/transform.scale : beside ? 0 : deviceScreenLeft(profile,view)*u;
    switch(profile.style) {
        case DeviceControlStyle::e2: paintE2Controls(canvas,profile,width*u,pressed);break;
        case DeviceControlStyle::zire72: paintZire72Controls(canvas,profile,width*u,pressed);break;
        case DeviceControlStyle::m515: paintM515Controls(canvas,profile,width*u,pressed,m515Look);break;
        case DeviceControlStyle::iiix: paintIIIxControls(canvas,profile,width*u,pressed,iiixLook);break;
        case DeviceControlStyle::iiie: paintIIIxControls(canvas,profile,width*u,pressed,iiieLook);break;
        case DeviceControlStyle::iiixe: paintIIIxControls(canvas,profile,width*u,pressed,iiixeLook);break;
        case DeviceControlStyle::iii: paintIIIxControls(canvas,profile,width*u,pressed,palmIIILook);break;
        case DeviceControlStyle::m125: paintM125Controls(canvas,profile,width*u,pressed,m125Look);break;
        case DeviceControlStyle::m100: paintM125Controls(canvas,profile,width*u,pressed,m100Look);break;
        case DeviceControlStyle::m105: paintM125Controls(canvas,profile,width*u,pressed,m105Look);break;
        case DeviceControlStyle::v: paintVControls(canvas,profile,width*u,pressed,vLook);break;
        case DeviceControlStyle::vx: paintVControls(canvas,profile,width*u,pressed,vxLook);break;
        case DeviceControlStyle::m500: paintM515Controls(canvas,profile,width*u,pressed,m500Look);break;
        case DeviceControlStyle::c500: paintM515Controls(canvas,profile,width*u,pressed,c500Look);break;
        case DeviceControlStyle::m505: paintM515Controls(canvas,profile,width*u,pressed,m505Look);break;
        case DeviceControlStyle::m520: paintM515Controls(canvas,profile,width*u,pressed,m520Look);break;
        case DeviceControlStyle::m130: paintM125Controls(canvas,profile,width*u,pressed,m130Look);break;
        case DeviceControlStyle::iiic: paintIIIcControls(canvas,profile,width*u,pressed);break;
        case DeviceControlStyle::tg50: paintTg50Controls(canvas,profile,profile.width,pressed,view,transform);break;
        case DeviceControlStyle::zodiac:
            paintZodiacControls(canvas,profile,pressed,stick,DeviceControlSection::below,0,float(profile.width),profile.height);
            break;
        case DeviceControlStyle::ipaq210: paintIpaq210Controls(canvas,profile,width*u,pressed);break;
        case DeviceControlStyle::rx1950: paintRx1950Controls(canvas,profile,width*u,pressed,stick);break;
        case DeviceControlStyle::h4350: paintH4350Controls(canvas,profile,width*u,pressed,view);break;
        case DeviceControlStyle::treo650: paintTreo650Controls(canvas,profile,width*u,pressed,view);break;
        case DeviceControlStyle::zire31: paintZire31Controls(canvas,profile,width*u,pressed);break;
        case DeviceControlStyle::palmZ22: paintPalmZ22Controls(canvas,profile,width*u,pressed);break;
        case DeviceControlStyle::pilot:
        case DeviceControlStyle::pilotPersonal:
        case DeviceControlStyle::pilotEarly: paintPilotControls(canvas,profile,width*u,pressed);break;
        case DeviceControlStyle::t415: paintT415Controls(canvas,profile,beside ? profile.width : width*u,pressed,false,beside);break;
        case DeviceControlStyle::n710c: paintN710cControls(canvas,profile,beside ? profile.width : width*u,pressed,false,beside);break;
        case DeviceControlStyle::nx70v: paintNx70vControls(canvas,profile,pressed,view,transform);break;
        default: paintTxControls(canvas,profile,width*u,pressed);
    }
    if (stick.lampShown) {
        switch (profile.style) {
            case DeviceControlStyle::m500:
            case DeviceControlStyle::m505:
            case DeviceControlStyle::m515:
            case DeviceControlStyle::m520:
            case DeviceControlStyle::c500:
                paintLedLamp(canvas, width * u / 2.f + 29, 12, stick.lamp, 1);
                break;
            case DeviceControlStyle::t415:
                paintLedLamp(canvas, (beside ? profile.width : width * u) - 16.f, 19, stick.lamp, 1);
                break;
            default: break;
        }
    }
    if(auto* texture=canvasTexture(renderer,canvas)) {
        const SDL_Rect dest{stripX,int(std::lround((height+transform.top)*scale)),canvas.w,canvas.h};
        SDL_RenderCopy(renderer,texture,nullptr,&dest);
        SDL_DestroyTexture(texture);
    }
    if(!deviceSideTabBelowScreen(profile,view))return;
    // The side tab left of the keyboard, on its own canvas in side tab units.
    const int tabWidth=int(transform.left);
    Canvas tab(tabWidth*u,0,scale/u);
    tab.w=int(tabWidth*scale);tab.h=canvas.h;
    tab.pixels.resize(size_t(tab.w)*tab.h);
    tab.originX=tabWidth*u;
    tab.originY=transform.sidebarTop*u;
    if(profile.style==DeviceControlStyle::nx70v)paintNx70vControls(tab,profile,pressed,view,transform,true);
    else paintTg50Controls(tab,profile,profile.width,pressed,view,transform,true);
    if(auto* texture=canvasTexture(renderer,tab)) {
        const SDL_Rect dest{0,int(std::lround(height*scale)),tab.w,tab.h};
        SDL_RenderCopy(renderer,texture,nullptr,&dest);
        SDL_DestroyTexture(texture);
    }
}

void drawDeviceSidebar(SDL_Renderer* renderer, const DeviceControlProfile& profile,
                       int screenWidth, int screenHeight, float scale, DeviceKeyMask pressed,
                       const DeviceControlView& view, DeviceStick stick) {
    if(deviceSideTabBesideButtons(profile,view)) {
        // Left of the silkscreen and strip, from the LCD's bottom to the strip's, in side tab units.
        const DeviceControlTransform transform(profile,screenWidth,view);
        const int u=profile.unit,tabWidth=int(transform.left);
        const int lcdBottom=screenHeight-profile.silkscreenHeight/u;
        const int rows=screenHeight+deviceControlsHeight(profile,screenWidth,view)-lcdBottom;
        Canvas tab(tabWidth*u,0,scale/u);
        tab.w=int(std::lround(transform.left*scale));tab.h=int(rows*scale);
        tab.pixels.resize(size_t(tab.w)*tab.h);
        tab.originX=tabWidth*u;
        tab.originY=(lcdBottom-screenHeight-transform.sidebarTop)*-u;
        if(profile.style==DeviceControlStyle::t415 || profile.style==DeviceControlStyle::n710c)
            paintT415BesideTab(tab,profile,pressed,float((transform.top-transform.sidebarTop)*u),transform.scale*u,
                               profile.style==DeviceControlStyle::n710c ? n710cBody : t415Body);
        else paintTg50Controls(tab,profile,profile.width,pressed,view,transform,true);
        if(auto* texture=canvasTexture(renderer,tab)) {
            const SDL_Rect dest{0,int(std::lround(lcdBottom*scale)),tab.w,tab.h};
            SDL_RenderCopy(renderer,texture,nullptr,&dest);
            SDL_DestroyTexture(texture);
        }
        return;
    }
    const int left=deviceScreenLeft(profile,view);
    if(!left)return;
    if(deviceControlsAround(profile,view)) {
        // One canvas per panel, each the window's height, in strip units from the panel's
        // authored left edge; the right one ends on the window's integer right edge.
        const int right=int(left*scale)+int(screenWidth*scale);
        const int windowWidth=int(deviceControlsWidth(profile,screenWidth,view)*scale);
        const int rows=screenHeight+deviceJogBarHeight(profile,view);
        const auto jog=deviceJogLandscape(profile,view);
        const int tab=jog==JogLandscape::beside ? int(profile.sideTabWidth/profile.unit*scale) : 0;
        for(bool second:{false,true}) {
            const int x0=second ? profile.panelWidth : 0;
            const int x=second ? right : tab;
            Canvas canvas(profile.panelWidth,rows*profile.unit,scale/profile.unit);
            canvas.w=second ? windowWidth-right : int(left*scale)-tab;
            canvas.h=int(rows*scale);
            canvas.pixels.assign(size_t(canvas.w)*canvas.h,Rgb{0,0,0});
            canvas.originX=-float(x0);
            if(profile.style==DeviceControlStyle::tg50) {
                // The grip's keys sit where deviceAroundOffset puts them.
                DeviceButton probe{};probe.bounds.x=x0;
                const float down=float(deviceAroundOffset(profile,probe,screenWidth,screenHeight,view).y*profile.unit);
                canvas.originY=down;
                paintClieGamepadPanel(canvas,profile,pressed,float(x0),float(x0+profile.panelWidth),-down,rows*profile.unit-down);
            } else paintZodiacControls(canvas,profile,pressed,stick,DeviceControlSection::around,float(x0),
                                       float(x0+profile.panelWidth),float(screenHeight*profile.unit),screenHeight);
            if(auto* texture=canvasTexture(renderer,canvas)) {
                const SDL_Rect dest{x,0,canvas.w,canvas.h};
                SDL_RenderCopy(renderer,texture,nullptr,&dest);
                SDL_DestroyTexture(texture);
            }
        }
        if(jog==JogLandscape::hidden)return;
        // The side tab on the TG50's body: a column left of the left grip, or a bar between the
        // grips under or over the screen with the tab turned on its side.
        const auto r=deviceJogLandscapeRect(profile,screenWidth,screenHeight,view);
        const auto& st=profile.sideTab;
        const int u=profile.unit;
        const bool turned=jog!=JogLandscape::beside;
        SDL_Rect dest=turned ? SDL_Rect{int(left*scale),jog==JogLandscape::under ? int(screenHeight*scale) : 0,
                                        right-int(left*scale),0}
                             : SDL_Rect{0,0,tab,int(rows*scale)};
        if(turned)dest.h=(jog==JogLandscape::under ? int(rows*scale) : int(r.h*scale))-dest.y;
        Canvas canvas(1,1,scale/u);
        canvas.w=dest.w;canvas.h=dest.h;
        canvas.pixels.assign(size_t(canvas.w)*canvas.h,Rgb{0,0,0});
        canvas.turned=turned;
        if(turned) {
            canvas.originX=-(st.x+st.w-(dest.y/scale-r.y)*u);
            canvas.originY=-(st.y+(dest.x/scale-r.x)*u);
        } else {
            canvas.originX=-(st.x-r.x*u);
            canvas.originY=-(st.y-r.y*u);
        }
        paintClieJogLandscape(canvas,profile,pressed,jog,float(rows*u));
        if(auto* texture=canvasTexture(renderer,canvas)) {
            SDL_RenderCopy(renderer,texture,nullptr,&dest);
            SDL_DestroyTexture(texture);
        }
        return;
    }
    Canvas canvas(left*profile.unit,screenHeight*profile.unit,scale/profile.unit);
    // Match the LCD's integer left edge at fractional scales.
    canvas.w=int(left*scale);
    canvas.pixels.resize(size_t(canvas.w)*canvas.h);
    canvas.originX=left*profile.unit;
    canvas.originY=screenHeight*profile.unit;
    const DeviceControlTransform transform(profile,screenWidth,view);
    if(profile.style==DeviceControlStyle::t415)paintT415Controls(canvas,profile,screenWidth*profile.unit,pressed,true);
    else if(profile.style==DeviceControlStyle::n710c)paintN710cControls(canvas,profile,screenWidth*profile.unit,pressed,true);
    else if(profile.style==DeviceControlStyle::nx70v)paintNx70vControls(canvas,profile,pressed,view,transform,true);
    else paintTg50Controls(canvas,profile,profile.width,pressed,view,transform,true);
    if(auto* texture=canvasTexture(renderer,canvas)) {
        const SDL_Rect dest{0,0,canvas.w,canvas.h};
        SDL_RenderCopy(renderer,texture,nullptr,&dest);
        SDL_DestroyTexture(texture);
    }
}

SDL_Texture* createDeviceSilkscreen(SDL_Renderer* renderer, const DeviceSilkscreen& silkscreen, float scale) {
    if(!silkscreen.count)return nullptr;
    Canvas canvas(silkscreen.width,silkscreen.height,scale/silkscreen.unit);
    paintSilkscreen(canvas,silkscreen);
    return canvasTexture(renderer,canvas);
}

const DanaKeyboardArt& danaKeyboardArt() {
    // Rows follow the Dana User's Guide front panel figure: 17 equal top keys, then a 14.5-key
    // wide board with the arrows' lower row standing out below its right end.
    using M=DanaKeyMark;
    static const DanaKeyArt keys[] = {
        {"power",{11,10,34,34},"on/off","","",M::none,true},
        {"f1",{45,10,34,34},"F1","","",M::none,true},{"f2",{79,10,34,34},"F2","","",M::none,true},
        {"f3",{113,10,34,34},"F3","","",M::none,true},{"f4",{147,10,34,34},"F4","","",M::none,true},
        {"f5",{181,10,34,34},"F5","","",M::none,true},{"f6",{215,10,34,34},"F6","","",M::none,true},
        {"f7",{249,10,34,34},"F7","","",M::none,true},{"f8",{283,10,34,34},"F8","","",M::none,true},
        {"calendar",{317,10,34,34},"date","","new",M::none,true},
        {"address",{351,10,34,34},"address","","cancel",M::none,true},
        {"todo",{385,10,34,34},"to do","","done",M::none,true},
        {"memo",{419,10,34,34},"memo","","note",M::none,true},
        {"find",{453,10,34,34},"find","","contrast",M::none,true},
        {"menu",{487,10,34,34},"menu","","calc",M::none,true},
        {"apps",{521,10,34,34},"apps","","",M::apps,true},
        {"send",{555,10,34,34},"send","","sync",M::none,true},

        {"`",{10,46,40,40},"`","~","",M::none},{"1",{50,46,40,40},"1","!","",M::none},
        {"2",{90,46,40,40},"2","@","",M::none},{"3",{130,46,40,40},"3","#","",M::none},
        {"4",{170,46,40,40},"4","$","",M::none},{"5",{210,46,40,40},"5","%","",M::none},
        {"6",{250,46,40,40},"6","^","",M::none},{"7",{290,46,40,40},"7","&","",M::none},
        {"8",{330,46,40,40},"8","*","",M::none},{"9",{370,46,40,40},"9","(","",M::none},
        {"0",{410,46,40,40},"0",")","",M::none},{"-",{450,46,40,40},"-","_","",M::none},
        {"=",{490,46,40,40},"=","+","",M::none},
        {"backspace",{530,46,60,40},"backspace","","",M::backspace},

        {"tab",{10,86,60,40},"tab","","",M::tab},
        {"q",{70,86,40,40},"Q","","",M::none},{"w",{110,86,40,40},"W","","",M::none},
        {"e",{150,86,40,40},"E","","",M::none},{"r",{190,86,40,40},"R","","",M::none},
        {"t",{230,86,40,40},"T","","",M::none},{"y",{270,86,40,40},"Y","","",M::none},
        {"u",{310,86,40,40},"U","","",M::none},{"i",{350,86,40,40},"I","","",M::none},
        {"o",{390,86,40,40},"O","","",M::none},{"p",{430,86,40,40},"P","","",M::none},
        {"[",{470,86,40,40},"[","{","",M::none},{"]",{510,86,40,40},"]","}","",M::none},
        {"\\",{550,86,40,40},"\\","|","",M::none},

        {"caps",{10,126,70,40},"caps lock","","",M::none},
        {"a",{80,126,40,40},"A","","",M::none},{"s",{120,126,40,40},"S","","",M::none},
        {"d",{160,126,40,40},"D","","",M::none},{"f",{200,126,40,40},"F","","",M::none},
        {"g",{240,126,40,40},"G","","",M::none},{"h",{280,126,40,40},"H","","",M::none},
        {"j",{320,126,40,40},"J","","",M::none},{"k",{360,126,40,40},"K","","",M::none},
        {"l",{400,126,40,40},"L","","",M::none},{";",{440,126,40,40},";",":","",M::none},
        {"'",{480,126,40,40},"'","\"","",M::none},
        {"enter",{520,126,70,40},"enter","","ok",M::enter},

        {"lshift",{10,166,90,40},"shift","","",M::none},
        {"z",{100,166,40,40},"Z","","",M::none},{"x",{140,166,40,40},"X","","",M::none},
        {"c",{180,166,40,40},"C","","",M::none},{"v",{220,166,40,40},"V","","",M::none},
        {"b",{260,166,40,40},"B","","",M::none},{"n",{300,166,40,40},"N","","",M::none},
        {"m",{340,166,40,40},"M","","",M::none},{",",{380,166,40,40},",","<","",M::none},
        {".",{420,166,40,40},".",">","",M::none},{"/",{460,166,40,40},"/","?","",M::none},
        {"rshift",{500,166,90,40},"shift","","",M::none},

        {"ctrl",{10,206,50,40},"ctrl","","",M::none},
        {"function",{60,206,50,40},"alt\noption","","function",M::none},
        {"command",{110,206,50,40},"","","",M::command},
        {"space",{160,206,220,40},"","","",M::none},
        {"escape",{380,206,40,40},"esc","","",M::none},
        {"delete",{420,206,40,40},"del","","delete...",M::none},
        {"up",{503,206,44,40},"","","PgUp",M::up},
        {"left",{460,246,43,34},"","","show",M::left},
        {"down",{503,246,44,34},"","","PgDn",M::down},
        {"right",{547,246,43,34},"","","details",M::right},
    };
    static const DanaKeyboardArt art{600,292,keys,std::size(keys),{8,8,584,240},{458,244,134,38}};
    return art;
}

void drawDanaKeyboard(SDL_Renderer* renderer, const SDL_Rect& dest, const DanaKeysHeld& held) {
    const auto& art=danaKeyboardArt();
    if(dest.w<=0 || dest.h<=0)return;
    Canvas canvas(art.width,art.height,float(dest.w)/art.width);
    canvas.w=dest.w;canvas.h=dest.h;
    canvas.pixels.resize(size_t(canvas.w)*canvas.h);
    paintDanaKeyboard(canvas,held);
    if(auto* texture=canvasTexture(renderer,canvas)) {
        SDL_RenderCopy(renderer,texture,nullptr,&dest);
        SDL_DestroyTexture(texture);
    }
}

void drawDanaKeyCaps(SDL_Renderer* renderer,const SDL_Rect& dest,int width,int height,
                     const DanaKeyArt* keys,size_t count,const std::vector<bool>& held) {
    if(dest.w<=0||dest.h<=0||width<=0||height<=0)return;
    Canvas canvas(width,height,float(dest.w)/width);
    for(size_t i=0;i<count;++i)paintDanaKey(canvas,keys[i],i<held.size()&&held[i]);
    if(auto* texture=canvasTexture(renderer,canvas)) {
        SDL_RenderCopy(renderer,texture,nullptr,&dest);
        SDL_DestroyTexture(texture);
    }
}

const RevoArt& revoArt(RevoLegends legends) {
    // Rows, cap sizes and legends follow photos of the Revo; row and column are the Windermere
    // keyboard matrix (port A bit, KSCAN column) as MAME's psion5mx inputs give it. The matrix
    // places left unused are the 5mx's dictaphone keys. Silkscreen icons are in digitiser units at
    // the areas EPOC answers to (a tap sweep of the 1.06(390) ROM, LCD at (45,5)): five icons left
    // of the LCD, System under them and eight icons under the LCD.
    using M=RevoMark;
    const auto K=RevoPart::keyboard,S=RevoPart::silkscreen;
    const SDL_Rect none{0,0,0,0};
    constexpr int u=44,r1=10,r2=44,r3=78,r4=112,r5=146,h=34,w=46;
    auto n=[&](int i) {return 11+u*i;};
    auto q=[&](int i) {return 26+w*i;};
    auto a=[&](int i) {return 43+w*i;};
    auto z=[&](int i) {return 77+u*i;};
    static const RevoKeyArt uk[] = {
        {"esc",K,{n(0),r1,u,h},none,"Esc","","On\nOff",M::none,6,2},
        {"1",K,{n(1),r1,u,h},none,"1","!","_",M::none,5,0},{"2",K,{n(2),r1,u,h},none,"2","\"","#",M::none,4,0},
        {"3",K,{n(3),r1,u,h},none,"3","\xc2\xa3","\\",M::none,3,0},{"4",K,{n(4),r1,u,h},none,"4","$","~",M::none,2,0},
        {"5",K,{n(5),r1,u,h},none,"5","%","<",M::none,1,0},{"6",K,{n(6),r1,u,h},none,"6","^",">",M::none,0,0},
        {"7",K,{n(7),r1,u,h},none,"7","&","[",M::none,5,1},{"8",K,{n(8),r1,u,h},none,"8","*","]",M::none,4,1},
        {"9",K,{n(9),r1,u,h},none,"9","(","{",M::none,3,1},{"0",K,{n(10),r1,u,h},none,"0",")","}",M::none,2,1},
        {"del",K,{n(11),r1,u,h},none,"Del","","",M::del,1,1},

        {"q",K,{q(0),r2,w,h},none,"Q","","",M::none,5,2},{"w",K,{q(1),r2,w,h},none,"W","","",M::none,4,2},
        {"e",K,{q(2),r2,w,h},none,"E","","\xe2\x82\xac",M::none,3,2},{"r",K,{q(3),r2,w,h},none,"R","","",M::none,2,2},
        {"t",K,{q(4),r2,w,h},none,"T","","",M::none,1,2},{"y",K,{q(5),r2,w,h},none,"Y","","\xc3\x97",M::none,0,2},
        {"u",K,{q(6),r2,w,h},none,"U","","\xc3\xb7",M::none,5,3},{"i",K,{q(7),r2,w,h},none,"I","","+",M::none,4,3},
        {"o",K,{q(8),r2,w,h},none,"O","","-",M::none,3,3},{"p",K,{q(9),r2,w,h},none,"P","","=",M::none,2,3},
        {"enter",K,{q(10),r2,n(12)-q(10),h},{a(10),r3,n(12)-a(10),h},"Enter","","",M::enter,0,3},

        {"tab",K,{n(0),r3,a(0)-n(0),h},none,"Tab","","Caps",M::none,5,4},
        {"a",K,{a(0),r3,w,h},none,"A","","",M::none,4,4},{"s",K,{a(1),r3,w,h},none,"S","","",M::none,3,4},
        {"d",K,{a(2),r3,w,h},none,"D","","",M::none,2,4},{"f",K,{a(3),r3,w,h},none,"F","","",M::none,1,4},
        {"g",K,{a(4),r3,w,h},none,"G","","",M::none,0,4},{"h",K,{a(5),r3,w,h},none,"H","","",M::none,5,5},
        {"j",K,{a(6),r3,w,h},none,"J","","",M::none,4,5},{"k",K,{a(7),r3,w,h},none,"K","","",M::none,3,5},
        {"l",K,{a(8),r3,w,h},none,"L","",";",M::none,1,3},{"quote",K,{a(9),r3,w,h},none,"'","@",":",M::none,0,1},

        {"lshift",K,{n(0),r4,z(0)-n(0),h},none,"Shift","","",M::none,6,7},
        {"z",K,{z(0),r4,u,h},none,"Z","","",M::none,5,6},{"x",K,{z(1),r4,u,h},none,"X","","",M::none,4,6},
        {"c",K,{z(2),r4,u,h},none,"C","","",M::none,3,6},{"v",K,{z(3),r4,u,h},none,"V","","",M::none,2,6},
        {"b",K,{z(4),r4,u,h},none,"B","","",M::none,1,6},{"n",K,{z(5),r4,u,h},none,"N","","",M::none,0,6},
        {"m",K,{z(6),r4,u,h},none,"M","","contrast-",M::none,2,5},
        {"dot",K,{z(7),r4,u,h},none,".","?","contrast+",M::none,1,5},
        {"up",K,{z(8),r4,u,h},none,"","","PgUp",M::up,3,7},
        {"rshift",K,{z(9),r4,n(12)-z(9),h},none,"Shift","","",M::none,6,6},

        {"ctrl",K,{n(0),r5,48,h},none,"Ctrl","","",M::none,6,4},{"fn",K,{59,r5,48,h},none,"Fn","","",M::fn,6,5},
        {"menu",K,{107,r5,48,h},none,"Menu","","Dial",M::none,6,3},{"space",K,{155,r5,208,h},none,"","","",M::none,4,7},
        {"comma",K,{363,r5,u,h},none,",","/","Help",M::none,2,7},{"left",K,{407,r5,u,h},none,"","","Home",M::left,1,7},
        {"down",K,{451,r5,u,h},none,"","","PgDn",M::down,0,5},{"right",K,{495,r5,u,h},none,"","","End",M::right,0,7},

        {"icon-menu",S,{0,0,41,39},none,"Menu","","",M::menu,-1,-1},
        {"icon-clipboard",S,{0,39,41,36},none,"Clipboard","","",M::clipboard,-1,-1},
        {"icon-infrared",S,{0,75,41,34},none,"Infrared","","",M::infrared,-1,-1},
        {"icon-zoom-in",S,{0,109,41,35},none,"Zoom in","","",M::zoomIn,-1,-1},
        {"icon-zoom-out",S,{0,144,41,21},none,"Zoom out","","",M::zoomOut,-1,-1},
        {"icon-system",S,{0,170,66,38},none,"System","","",M::system,-1,-1},
        {"icon-contacts",S,{66,170,58,38},none,"Contacts","","",M::contacts,-1,-1},
        {"icon-agenda",S,{124,170,58,38},none,"Agenda","","",M::agenda,-1,-1},
        {"icon-email",S,{182,170,58,38},none,"Email","","",M::email,-1,-1},
        {"icon-phone",S,{240,170,58,38},none,"Phone","","",M::phone,-1,-1},
        {"icon-time",S,{298,170,58,38},none,"Time","","",M::time,-1,-1},
        {"icon-calc",S,{356,170,57,38},none,"Calc","","",M::calc,-1,-1},
        {"icon-jotter",S,{413,170,57,38},none,"Jotter","","",M::jotter,-1,-1},
        {"icon-extras",S,{470,170,57,38},none,"Extras","","",M::extras,-1,-1},
    };
    // US caps differ on 2, 3, 4, L, the key right of L, comma and full stop, as EPOC's US key map (EkData2)
    // types them.
    static const auto us=[] {
        std::array<RevoKeyArt,std::size(uk)> keys{};
        std::copy(std::begin(uk),std::end(uk),keys.begin());
        for(auto& k : keys) {
            const std::string_view name=k.name;
            if(name=="2") {k.upper="@";k.fn="~";}
            if(name=="3") {k.upper="#";k.fn="\\";}
            if(name=="4") {k.upper="$";k.fn="/";}
            if(name=="l") k.fn="|";
            if(name=="quote") {k.legend=":";k.upper="\"";k.fn=";";}
            if(name=="comma") k.upper="?";
            if(name=="dot") k.upper="'";
        }
        return keys;
    }();
    static const RevoArt ukArt{uk,std::size(uk)},usArt{us.data(),us.size()};
    return legends==RevoLegends::us ? usArt : ukArt;
}

void drawRevoControls(SDL_Renderer* renderer, const RevoLayout& layout, RevoVariant variant,
                      const RevoKeysHeld& held, bool chargeLight) {
    const auto& art=revoArt(revoDefaultLegends(variant));
    // One canvas per part at window pixels, in that part's units.
    auto draw=[&](const SDL_Rect& dest,float units,auto paint) {
        if(dest.w<=0 || dest.h<=0)return;
        Canvas canvas(1,1,float(dest.w)/units);
        canvas.w=dest.w;canvas.h=dest.h;
        canvas.pixels.assign(size_t(canvas.w)*canvas.h,Rgb{0,0,0});
        paint(canvas);
        if(auto* texture=canvasTexture(renderer,canvas)) {
            SDL_RenderCopy(renderer,texture,nullptr,&dest);
            SDL_DestroyTexture(texture);
        }
    };
    draw(layout.lid,revoBodyWidth,[&](Canvas& c) {paintRevoLid(c,variant,art,held,layout.keyboard.w>0);});
    draw(layout.keyboard,revoBodyWidth,[&](Canvas& c) {paintRevoKeyboard(c,variant,art,held,chargeLight);});
}

const ZaurusArt& zaurusArt() {
    // Keyboard rows, cap sizes and printed legends, Japanese included, follow photos of the
    // SL-C3000 and C1000 (the same keyboard); row and column are the Spitz keyboard matrix (the
    // Linux spitz keymap). Kana and Zen/Han are the matrix's two Japanese keys in that order. The
    // hard icons are printed on the bezel and aren't in the matrix.
    using M=ZaurusMark;
    const auto K=ZaurusPart::keyboard,I=ZaurusPart::icons,S=ZaurusPart::side;
    static const ZaurusKeyArt keys[] = {
        {"1",K,{25,20,34,26},"1","!","zoom-",M::none,0,1},{"2",K,{77,20,34,26},"2","\"","zoom+",M::none,1,1},
        {"3",K,{129,20,34,26},"3","#","dim-",M::none,0,2},{"4",K,{180,20,34,26},"4","$","dim+",M::none,1,2},
        {"5",K,{232,20,34,26},"5","%","",M::none,0,3},{"6",K,{284,20,34,26},"6","&","あ",M::none,0,4},
        {"7",K,{336,20,34,26},"7","'","ア",M::none,0,5},{"8",K,{388,20,34,26},"8","(","ｱ",M::none,1,5},
        {"9",K,{439,20,34,26},"9",")","A",M::none,0,6},{"0",K,{491,20,34,26},"0","~","A",M::none,0,7},
        {"backspace",K,{540,20,40,26},"BS","","Del",M::backspace,0,8},

        {"q",K,{17,60,44,32},"Q","","",M::none,2,1},{"w",K,{75,60,44,32},"W","","^",M::none,3,1},
        {"e",K,{133,60,44,32},"E","","=",M::none,2,2},{"r",K,{192,60,44,32},"R","","+",M::none,1,3},
        {"t",K,{250,60,44,32},"T","","[",M::none,2,3},{"y",K,{308,60,44,32},"Y","","]",M::none,1,4},
        {"u",K,{366,60,44,32},"U","","「",M::none,2,5},{"i",K,{424,60,44,32},"I","","」",M::none,1,6},
        {"o",K,{483,60,44,32},"O","","",M::none,1,7},{"p",K,{541,60,44,32},"P","","",M::none,1,8},

        {"tab",K,{16,106,30,32},"Tab","","Caps",M::none,2,0},
        {"a",K,{62,106,44,32},"A","","",M::none,4,1},{"s",K,{121,106,44,32},"S","","",M::none,3,2},
        {"d",K,{179,106,44,32},"D","",".",M::none,4,2},{"f",K,{238,106,44,32},"F","","\\",M::none,3,3},
        {"g",K,{296,106,44,32},"G","",";",M::none,2,4},{"h",K,{355,106,44,32},"H","",":",M::none,3,5},
        {"j",K,{413,106,44,32},"J","","*",M::none,2,6},{"k",K,{472,106,44,32},"K","","¥",M::none,2,7},
        {"l",K,{531,106,44,32},"L","","|",M::none,3,7},

        {"lshift",K,{14,152,36,32},"Shift","","",M::none,4,9},
        {"z",K,{66,152,44,32},"Z","","",M::none,5,1},{"x",K,{124,152,44,32},"X","","Cut",M::none,5,2},
        {"c",K,{183,152,44,32},"C","","Copy",M::none,4,3},{"v",K,{242,152,44,32},"V","","Paste",M::none,3,4},
        {"b",K,{300,152,44,32},"B","","_",M::none,4,4},{"n",K,{359,152,44,32},"N","","",M::none,4,5},
        {"m",K,{418,152,44,32},"M","","",M::none,3,6},
        {"rshift",K,{485,152,36,32},"Shift","","",M::none,3,9},
        {"enter",K,{531,152,56,34},"Enter","","",M::enter,4,8},

        {"fn",K,{10,198,40,32},"Fn","","",M::none,5,10},{"ctrl",K,{60,198,34,32},"Ctrl","","",M::none,0,0},
        {"kana",K,{104,198,36,32},"カナ\nひら","","記号",M::none,6,1},
        {"zenhan",K,{148,198,36,32},"全/半","","漢字",M::none,6,2},
        {"minus",K,{194,198,36,32},"-","","@",M::none,5,3},
        {"space",K,{244,198,120,32},"前候補\nSpace/変換","","音訓",M::none,5,4},
        {"comma",K,{380,198,34,32},"、,","/","<",M::none,5,5},{"dot",K,{424,198,34,32},"。.","?",">",M::none,4,6},

        {"up",K,{510,206,40,32},"","","",M::up,5,7},{"down",K,{510,286,40,32},"","","",M::down,6,7},
        {"left",K,{474,242,32,40},"","","",M::left,6,6},{"right",K,{554,242,32,40},"","","",M::right,6,8},
        {"ok",K,{510,242,40,40},"OK","","",M::ok,6,4},{"cancel",K,{418,282,36,36},"Cancel","","",M::cancel,6,3},

        {"calendar",K,{28,284,32,32},"Calendar","","Sync",M::calendar,4,0},
        {"address",K,{90,284,32,32},"Address","","",M::address,3,0},
        {"mail",K,{152,284,32,32},"Mail","","Check",M::mail,5,0},
        {"home",K,{215,284,32,32},"Home","","",M::home,6,0},
        {"menu",K,{278,284,32,32},"Menu","","",M::menu,6,5},
        {"power",K,{340,284,48,32},"Power","","",M::power,-1,-1},

        {"icon-dictionary",I,{8,6,80,52},"Dictionary","","",M::dictionary,-1,-1},
        {"icon-calendar",I,{104,6,80,52},"Calendar","","",M::calendar,-1,-1},
        {"icon-address",I,{200,6,80,52},"Address","","",M::address,-1,-1},
        {"icon-mail",I,{296,6,80,52},"Mail","","",M::mail,-1,-1},
        {"icon-home",I,{392,6,80,52},"Home","","",M::home,-1,-1},

        {"exjogup",S,{14,68,36,50},"Scroll up","","",M::jogUp,1,10},
        {"exjogdown",S,{14,118,36,50},"Scroll down","","",M::jogDown,1,9},
        {"exok",S,{14,20,36,44},"OK","","",M::ok,0,9},
        {"excancel",S,{14,172,36,44},"Cancel","","",M::cancel,0,10},
        {"expower",S,{14,320,36,44},"Power","","",M::power,-1,-1},
    };
    static const ZaurusArt art{keys,std::size(keys)};
    return art;
}

void drawZaurusControls(SDL_Renderer* renderer, const ZaurusLayout& layout, const ZaurusKeysHeld& held,
                        DeviceType5 device) {
    const auto colours = zaurusColours(device);
    // One canvas per part at window pixels, in that part's units.
    auto draw=[&](const SDL_Rect& dest,float units,auto paint) {
        if(dest.w<=0 || dest.h<=0)return;
        Canvas canvas(1,1,float(dest.w)/units);
        canvas.w=dest.w;canvas.h=dest.h;
        canvas.pixels.assign(size_t(canvas.w)*canvas.h,Rgb{0,0,0});
        paint(canvas);
        if(auto* texture=canvasTexture(renderer,canvas)) {
            SDL_RenderCopy(renderer,texture,nullptr,&dest);
            SDL_DestroyTexture(texture);
        }
    };
    draw(layout.keyboard,zaurusKeyboardWidth,[&](Canvas& c) {paintZaurusKeyboard(c,held,colours);});
    const bool turned=layout.style==ZaurusStyle::clamshell;
    draw(layout.icons,turned ? zaurusIconsDepth : zaurusIconsLength,[&](Canvas& c) {paintZaurusIcons(c,turned,held);});
    draw(layout.side,zaurusSideWidth,[&](Canvas& c) {paintZaurusSide(c,held,device==deviceTypeBorzoi);});
}
