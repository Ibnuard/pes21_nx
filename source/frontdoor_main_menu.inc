static void fd_menu_trapezoid(MasterLeagueRender *ui,float left_top,float right_top,
    float left_bottom,float right_bottom,float top,float bottom,
    float r,float g,float b,GLfloat *verts,int *quads) {
  MlDraw *draw=ml_ui_draw(ui,*quads,0);
  if(!draw)return;
  draw->color[0]=r;draw->color[1]=g;draw->color[2]=b;
  const float corners[][2]={{left_top,top},{right_top,top},{right_bottom,bottom},
      {left_top,top},{right_bottom,bottom},{left_bottom,bottom}};
  GLfloat *out=verts+*quads*24;
  for(unsigned i=0u;i<6u;i++) {
    out[i*4]=corners[i][0]*2.f-1.f;
    out[i*4+1]=1.f-corners[i][1]*2.f;
    out[i*4+2]=out[i*4+3]=0.f;
  }
  ++*quads;
}

static void fd_menu_panel(MasterLeagueRender *ui,float top,float knee,float foot,
    GLfloat *verts,int *quads) {
  const float knee_y=.854f;
  fd_menu_trapezoid(ui,0,top,0,knee,0,knee_y,.982f,.987f,.993f,verts,quads);
  fd_menu_trapezoid(ui,0,knee,0,foot,knee_y,1,.982f,.987f,.993f,verts,quads);
  fd_menu_trapezoid(ui,top-.002f,top+.005f,knee-.002f,knee+.005f,0,knee_y,
      .91f,.035f,.13f,verts,quads);
  fd_menu_trapezoid(ui,knee-.002f,knee+.005f,foot-.002f,foot+.005f,knee_y,1,
      .03f,.32f,.90f,verts,quads);
}

static void fd_menu_plate(MasterLeagueRender *ui,uint32_t action,float opacity,
    GLfloat *verts,int *quads) {
  MlDraw *plate=ml_ui_draw(ui,*quads,2);
  if(!plate)return;
  const int mini=action==NX_MAIN_MENU_MINI_NATIVE;
  const float left=mini ? .15f : 0.f;
  plate->texture=gl.frontdoor_menu_scene_tex[action];
  plate->color[3]=opacity;
  *quads+=emit_image_rect_uv(left*screen_width,0,(1.f-left)*screen_width,screen_height,
      mini ? .24f : 0.f,0,1,1,verts+*quads*24);
}

static void fd_menu_hero(MasterLeagueRender *ui,const FrontdoorView *v,
    GLfloat *verts,int *quads) {
  /* Normalize source-over alpha so the opaque plates keep their brightness
     when three or more menu poses overlap after a quick focus change. */
  float covered=0.f;
  for(uint32_t row=0;row<NX_MAIN_MENU_COUNT;row++) {
    const float weight=v->menu_weights[row];
    if(weight<=0.f)continue;
    covered+=weight;
    fd_menu_plate(ui,nx_menu_native(row),weight/covered,verts,quads);
  }
  const float aspect=screen_height/(float)screen_width;
  const float drift=sinf(v->menu_idle_phase*6.2831853f);
  for(uint32_t row=0;row<NX_MAIN_MENU_COUNT;row++) {
    const float weight=v->menu_weights[row];
    if(weight<=0.f)continue;
    const uint32_t portrait=nx_menu_portrait(row);
    const float leaving=1.f-weight;
    const int mini=portrait==4u;
    const float h=(mini ? .804f : .959f)*(1.f-.032f*leaving);
    const float w=h*aspect*(mini ? 1.f : .75f);
    const float slide=(row&1u ? -.065f : .077f)*leaving;
    const float bottom=mini ? .931f : 1.f;
    fd_sliding_image(ui,gl.main_menu_portrait_tex[portrait],
        .782f-w*.5f+slide+drift*.0045f,bottom-h,w,h,weight,verts,quads);
  }

  /* Move all three points together to preserve both angles during focus changes. */
  static const float offsets[]={.000f,.015f,.033f,.023f,-.008f};
  float offset=0.f;
  for(uint32_t row=0;row<NX_MAIN_MENU_COUNT;row++) {
    offset+=v->menu_weights[row]*offsets[nx_menu_native(row)];
  }
  fd_menu_panel(ui,.352f+offset,.211f+offset,.410f+offset,verts,quads);
}

enum { FD_ICON_TWO_PLAYERS=5, FD_ICON_CALENDAR, FD_ICON_FLAG, FD_ICON_FOOTBALLER,
  FD_ICON_NEW, FD_ICON_CONTINUE, FD_MENU_ICON_COUNT };

static void fd_menu_icon(MasterLeagueRender *ui,uint32_t action,float x,float center_y,
    int selected,GLfloat *verts,int *quads) {
  MlDraw *draw=ml_ui_draw(ui,*quads,4);
  if(!draw)return;
  draw->texture=gl.frontdoor_menu_icons_tex;
  if(!selected) {
    draw->color[0]=.036f;draw->color[1]=.067f;draw->color[2]=.145f;
  }
  const float h=.050f,w=h*screen_height/screen_width;
  const float cell=1.f/FD_MENU_ICON_COUNT;
  *quads+=emit_image_rect_uv(x*screen_width,(center_y-h*.5f)*screen_height,
      w*screen_width,h*screen_height,action*cell,0,(action+1)*cell,1,verts+*quads*24);
}

static void fd_submenu_row(MasterLeagueRender *ui,const char *label,unsigned icon,
    float y,int selected,GLfloat *verts,int *quads) {
  const float x=.043f,w=.232f,h=.081f,cy=y+h*.5f;
  const float text_height=strlen(label)>15u ? .029f : .034f;
  if(selected) {
    fd_menu_trapezoid(ui,x+.003f,x+w,x-.004f,x+w-.015f,y,y+h,.025f,.185f,.68f,verts,quads);
    fd_menu_trapezoid(ui,x+.003f,x+.009f,x-.004f,x+.002f,y,y+h,.93f,.055f,.18f,verts,quads);
  }
  fd_menu_icon(ui,icon,x+.016f,cy,selected,verts,quads);
  fd_text(ui,label,x+.058f,fd_cap_top(cy,text_height),w-.068f,text_height,
      selected ? -1 : -2,verts,quads);
}

static void fd_match_menu(MasterLeagueRender *ui,const FrontdoorView *v,GLfloat *verts,int *quads) {
  typedef struct {
    const char *title;
    unsigned scene, portrait;
    float panel_offset;
    unsigned icon[3];
    const char *details[3];
  } Submenu;
  static const Submenu match={"MATCH",0,0,-.016f,{0,FD_ICON_TWO_PLAYERS},
      {"Play against the computer","Play together on one console"}};
  static const Submenu modes={"MODES",2,1,.002f,{2,FD_ICON_CALENDAR,FD_ICON_FLAG},
      {"Compete in a cup","Play through a season","Manage your club"}};
  static const Submenu mini={"MINI SOCCER",4,4,.012f,{0,2,FD_ICON_FOOTBALLER},
      {"Play a friendly match","Face nine opponents","Build your player career"}};
  static const Submenu league={"LEAGUE",2,1,-.006f,{FD_ICON_NEW,FD_ICON_CONTINUE},
      {"Set up a new season","Open a saved season"}};
  static const Submenu cup={"CUP",2,1,.019f,{FD_ICON_NEW,FD_ICON_CONTINUE},
      {"Set up a new cup","Open a saved cup"}};
  static const Submenu story={"BECOME FOOTBALLER",4,4,.028f,{FD_ICON_NEW,FD_ICON_CONTINUE},
      {"Create your footballer","Open a saved career"}};
  static const char *const story_labels[]={"NEW GAME","CONTINUE"};
  const Submenu *menu=v->page==FD_MATCH ? &match : v->page==FD_MODES ? &modes :
      v->page==FD_MINI_MODES ? &mini : v->page==FD_LEAGUE_LANDING ? &league :
      v->page==FD_MINI_STORY ? &story : &cup;
  const unsigned count=menu==&modes || menu==&mini ? 3u : 2u;
  const unsigned focus=v->focus<count ? v->focus : 0u;
  float position=0.f,total=0.f;
  for(unsigned i=0u;i<count;++i) {
    position+=i*v->menu_weights[i];
    total+=v->menu_weights[i];
  }
  position=total>.001f ? position/total : focus;
  const float pose=position-(count-1u)*.5f;
  fd_menu_plate(ui,menu->scene,1.f,verts,quads);
  const int pair=menu==&mini || menu==&story;
  const float h=(pair ? .77f : .87f)+pose*.024f;
  const float w=h*screen_height/screen_width*(pair ? 1.f : .75f);
  const float bottom=pair ? .894f : .940f;
  fd_sliding_image(ui,gl.main_menu_portrait_tex[menu->portrait],
      .789f-w*.5f+pose*.021f,bottom-h,w,h,1.f,verts,quads);
  const float offset=menu->panel_offset+pose*.012f;
  fd_menu_panel(ui,.391f+offset,.249f+offset,.444f+offset,verts,quads);
  fd_brand(ui,.045f,.062f,.150f,verts,quads);
  fd_text(ui,menu->title,.043f,.173f,.270f,.052f,-2,verts,quads);
  for(unsigned i=0u;i<count;++i)
    fd_submenu_row(ui,menu==&story ? story_labels[i] : v->rows[i].label,
        menu->icon[i],.316f+i*.109f,i==focus,verts,quads);
  const char *headline=menu==&story ? story_labels[focus] : v->rows[focus].label;
  fd_text(ui,headline,.424f,.393f,.226f,strlen(headline)>15u ? .046f : .059f,-1,verts,quads);
  fd_text(ui,menu->details[focus],.416f,.483f,.242f,.030f,-1,verts,quads);
  if(v->status[0] && !v->mini_players_open)
    fd_text(ui,v->status,.044f,.799f,.207f,.0264f,-2,verts,quads);
}

static void fd_menu(MasterLeagueRender *ui,const FrontdoorView *v,GLfloat *verts,int *quads) {
  static const char *const labels[]={"MATCH","CREDITS","MODES","SETTINGS","MINI SOCCER"};
  static const char *const descriptions[]={"Play a friendly match","Meet the FootballNX team",
      "Compete for trophies","Set up your game","Seven players a side"};
  const uint32_t focus=nx_menu_native(v->focus);
  fd_menu_hero(ui,v,verts,quads);
  fd_brand(ui,.044f,.076f,.222f,verts,quads);
  for(uint32_t row=0;row<NX_MAIN_MENU_COUNT;row++) {
    const uint32_t action=nx_menu_native(row);
    const float x=NX_MENU_LEFT,y=NX_MENU_TOP+row*NX_MENU_ROW_PITCH;
    const float end=x+NX_MENU_WIDTH,bottom=y+NX_MENU_ROW_HEIGHT;
    const float cy=y+NX_MENU_ROW_HEIGHT*.5f;
    const int selected=v->focus==row;
    if(selected) {
      fd_menu_trapezoid(ui,x+.004f,end,x-.004f,end-.015f,y,bottom,.025f,.185f,.68f,verts,quads);
      fd_menu_trapezoid(ui,x+.004f,x+.010f,x-.004f,x+.002f,y,bottom,.93f,.055f,.18f,verts,quads);
    }
    fd_menu_icon(ui,action,x+.014f,cy,selected,verts,quads);
    fd_text(ui,labels[action],x+.054f,fd_cap_top(cy,.035f),
        NX_MENU_WIDTH-.061f,.035f,selected ? -1 : -2,verts,quads);
  }

  const float headline_x=.338f;
  if(focus==NX_MAIN_MENU_MINI_NATIVE) {
    fd_text(ui,"MINI",headline_x,.319f,.196f,.103f,-1,verts,quads);
    fd_text(ui,"SOCCER",headline_x,.405f,.196f,.103f,-1,verts,quads);
  } else {
    fd_text(ui,labels[focus],headline_x,.388f,.196f,.079f,-1,verts,quads);
  }
  const float description_y=focus==NX_MAIN_MENU_MINI_NATIVE ? .504f : .468f;
  fd_text(ui,descriptions[focus],headline_x,description_y,.196f,.030f,-1,verts,quads);

  const float glyph=.039f,glyph_w=glyph*screen_height/screen_width;
  ml_ui_image(ui,switch_button_texture("A"),0,.039f,.927f,glyph_w,glyph,verts,quads);
  fd_text(ui,"OPEN",.068f,fd_cap_top(.9465f,.026f),.046f,.026f,-2,verts,quads);
  ml_ui_image(ui,switch_button_texture("LS"),0,.121f,.927f,glyph_w,glyph,verts,quads);
  fd_text(ui,"SELECT",.150f,fd_cap_top(.9465f,.026f),.066f,.026f,-2,verts,quads);
}
