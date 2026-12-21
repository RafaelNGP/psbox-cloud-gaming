// SPDX-License-Identifier: GPL-3.0-or-later
// Presentation helpers for the original UM table. Hit testing uses the same rectangles.
static void unoCaption(ui::Canvas& c, const ui::Fonts& f, ui::Rect r, const std::string& text,
                       int size, ui::Color color) {
    while (size > 17 && f.bold.measure(text,size) > r.w) size -= 2;
    const int x = r.x + std::max(0,(r.w-f.bold.measure(text,size))/2);
    const int y = f.bold.centeredY(r.y,r.h,size);
    f.bold.drawTruncated(c,text,x+1,y+3,size,r.w,ui::rgba(0,0,0,200));
    f.bold.drawTruncated(c,text,x,y,size,r.w,color);
}

static ui::Rect unoSecondaryDrawRect(int width, int height) {
    const auto button = unoBuyLabelRect(unoDeckRect({0, 0, width, height}, true));
    return {(width - button.w) / 2, height - 72 - button.h / 2, button.w, button.h};
}

static void unoDrawButton(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect rect,
                          bool focused, bool passMode = false) {
    const auto label = passMode ? loftContextText("PASSAR", "Passar")
                                : loftContextText("COMPRAR", "Comprar");
    const ui::Color bg = focused ? kGold : (passMode ? ui::rgba(56, 36, 12) : ui::rgba(16, 18, 20));
    const ui::Color fg = focused ? ui::rgba(10, 16, 24) : (passMode ? kGold : kTextPrimary);
    canvas.fillRect(rect, bg, 30);
    canvas.strokeRect(rect, kGold, 3, 30);
    unoCaption(canvas, fonts, rect, label, 34, fg);
}

static void unoTurnPlaque(ui::Canvas& c, const ui::Fonts& f, int cx, int width,
                          const std::string& title) {
    constexpr int cy = 137, radius = 34;
    const int half = std::clamp(f.bold.measure(title, 46) / 2 + 58, 200, width / 5);
    const auto gold = ui::rgba(248, 192, 70);
    const auto dark = ui::rgba(10, 26, 28);
    // Nested bevels with a highlight on the upper edge of the brass.
    for (int y = -radius; y <= radius; ++y) {
        const int w = half - std::abs(y);
        c.fillRect({cx-w, cy+y+5, 2*w, 1}, ui::rgba(0,0,0,100));
        c.fillRect({cx-w, cy+y, 2*w, 1}, y < 0 ? ui::rgba(255,221,123) : gold);
        if (std::abs(y) <= radius-3) c.fillRect({cx-w+4,cy+y,2*w-8,1}, dark);
        if (std::abs(y) <= radius-7) c.fillRect({cx-w+10,cy+y,2*w-20,1}, gold);
        if (std::abs(y) <= radius-8) c.fillRect({cx-w+12,cy+y,2*w-24,1}, ui::rgba(5,57-y/2,59-y/2));
    }
    for (int side : {-1, 1}) {
        const int x = cx + side * (half+22);
        for (int y=-10; y<=10; ++y) {
            const int d=10-std::abs(y);
            c.fillRect({x-d,cy+y,2*d+1,1},gold);
        }
        for (int i=0; i<90; ++i)
            c.fillRect({x+side*(18+i),cy-1,1,3},ui::withAlpha(gold,255-i*2));
    }
    unoCaption(c,f,{cx-half+44,cy-radius,2*half-88,2*radius},title,46,ui::rgba(255,225,144));
}

static void unoChoice(ui::Canvas& c, const ui::Fonts& f, bool right, bool result,
                      bool selected, const char* text) {
    const auto r = unoChoiceRect(c.width(),c.height(),right,result);
    c.fillRect(r,selected ? ui::rgba(89,58,12) : ui::rgba(28,31,36),18);
    c.strokeRect(r,selected ? kGold : kBorderMuted,selected ? 4 : 2,18);
    unoCaption(c,f,{r.x+10,r.y,r.w-20,r.h},text,30,kTextPrimary);
}

void LoftScreen::requestUnoExit() {
    if (unoLocalSeat()<0 || uno().isGameOver()) { setMode(Mode::Explore); return; }
    unoExitOpen_ = true;
    unoExitSelected_ = false;
    secondaryDirty_ = true;
}

bool LoftScreen::clickUnoExit(int x,int y,int w,int h) {
    for (bool right : {false,true}) {
        if (!pointInRect(x,y,unoChoiceRect(w,h,right))) continue;
        unoExitOpen_ = false;
        secondaryDirty_ = true;
        if (right) setMode(Mode::Explore);
        break;
    }
    return true;
}

void LoftScreen::renderUnoExit(ui::Canvas& c) {
    int w=c.width(), h=c.height();
    c.fillRect({0,0,w,h},ui::rgba(0,0,0,156));
    const ui::Rect panel{w/2-450,h/2-168,900,336};
    c.fillRect(panel,ui::rgba(19,21,25,252),28);
    c.strokeRect(panel,kGold,2,28);
    unoCaption(c,fonts_,{panel.x+24,panel.y+28,852,70},loftText("Sair da partida?"),46,kTextPrimary);
    if (unoTableActive())
        unoCaption(c,fonts_,{panel.x+24,panel.y+104,852,60},
                   loftText("A IA vai jogar no seu lugar até você voltar."),30,kTextPrimary);
    unoChoice(c,fonts_,false,false,!unoExitSelected_,loftText("Continuar jogando"));
    unoChoice(c,fonts_,true,false,unoExitSelected_,loftText("Sair"));
}

// Cache the rotated backs for each hand size. Only counts enter this renderer.
static void unoFan(ui::Canvas& c,ui::Rect area,int count) {
    if (!count) return;
    const auto art = cards::getCardAssetScaled("um/card_back.png",48,68);
    if (!art || art->px.empty()) return;
    // Large hands use a second row to keep the cards distinguishable.
    const int rows = (count+14)/15;
    for (int row=0;row<rows;++row) {
        const int n = std::min(15,count-15*row);
        static std::array<ui::Image,16> fans{};
        auto& fan = fans[n];
        if (fan.px.empty()) {
            fan.w=area.w; fan.h=area.h;
            fan.px.resize(fan.w*fan.h);
            const float step = std::min(.32f,2.12f/std::max(1,n-1));
            for (int i=0;i<n;++i) {
                const float angle = (i-(n-1)*.5f)*step;
                const float co=std::cos(angle), si=std::sin(angle);
                const int cx=155+int(120*si), cy=154-int(120*co);
                for (int v=std::max(0,cy-43);v<std::min(fan.h,cy+44);++v) {
                    for (int u=std::max(0,cx-43);u<std::min(fan.w,cx+44);++u) {
                        const int a=int(std::floor((u-cx)*co+(v-cy)*si+24));
                        const int b=int(std::floor((v-cy)*co-(u-cx)*si+34));
                        if (a<0 || b<0 || a>=48 || b>=68) continue;
                        const int edge=std::min({a,b,47-a,67-b});
                        if (std::min(a,47-a)+std::min(b,67-b)<3) continue;
                        fan.px[v*fan.w+u] = edge<2 ? kGold : art->px[b*48+a];
                    }
                }
            }
        }
        const int rise = row * std::min(32, 55 / std::max(1, rows - 1));
        c.drawImage(fan, area.x, area.y - rise);
    }
}

static void unoArrows(ui::Canvas& c, ui::Rect box, int direction, float time, bool dual) {
    const float middle = dual ? 553.f : 402.f;
    const int span = dual ? 432 : (box.w < 1600 ? 375 : 411);
    for (int side : {-1,1}) {
        const int sign=side*direction;
        const float center=box.x+box.w*.5f;
        const float phase=8*std::sin(time*2.5f);
        for (int t=-115;t<=90;++t) {
            const float offset=t+phase;
            const float x=center+side*(span-offset*offset*.0026f);
            const float y=middle+sign*offset;
            const float radius=1.4f+(t+115)*.014f;
            c.fillCircle(x,y,radius,kGold);
        }
        // A pointed arrowhead aligned with the tangent, including reverse turns.
        const float end=90+phase;
        const float x=center+side*(span-end*end*.0026f);
        const float y=middle+sign*end;
        const float dx=-side*.0052f*end;
        for (int i=0;i<=32;++i) {
            const float width=(32-i)*.52f;
            const float u=x+dx*(i-5), v=y+sign*(i-5);
            c.line(u-width,v+sign*dx*width,u+width,v-sign*dx*width,2,kGold);
        }
    }
}
