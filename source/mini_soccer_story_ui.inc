/* Story uses the same cards, badges and controller sprites as Mini Competition. */
static const char *const fd_story_roles[] = {"DEFENDER", "MIDFIELDER", "FORWARD"};
static const char *const fd_story_actions[] = {"TACKLES WON", "PASSES COMPLETED", "SHOTS ON TARGET", "GOALS"};
static const char *const fd_story_attributes[] = {"", "BALL WINNING", "LOW PASS", "FINISHING"};

static unsigned fd_story_experience(const MiniStoryView *s,float mix) {
  if(s->page!=MINI_STORY_RECEIPT)return s->xp;
  const unsigned gain=s->result.xp;
  const unsigned total=s->xp+(s->ready ? 0u : gain);
  const unsigned before=total>=gain ? total-gain : 0u;
  return before+(unsigned)((total-before)*fminf(1.f,fmaxf(0.f,mix))+.5f);
}

static void fd_story_experience_bar(MasterLeagueRender *ui,unsigned xp,float y,
    GLfloat *verts,int *quads) {
  const float x=.065f,w=.247f,text_h=.028f;
  const float fill=fminf(1.f,(float)xp/MINI_STORY_STARTER_XP);
  char amount[32];
  if(xp>=MINI_STORY_STARTER_XP)
    snprintf(amount,sizeof(amount),"%u",xp);
  else
    snprintf(amount,sizeof(amount),"%u / %u",xp,MINI_STORY_STARTER_XP);
  const float amount_w=measure_efootball_line_mode(amount,(int)strlen(amount),
      text_h*screen_height,EFOOTBALL_FONT_BOLD,0)/screen_width;
  fd_text(ui,"EXP",x,fd_cap_top(y,text_h),.065f,text_h,-2,verts,quads);
  fd_text(ui,amount,x+w-amount_w,fd_cap_top(y,text_h),amount_w+.001f,text_h,-2,verts,quads);
  fd_rect(ui,x,y+.022f,w,.014f,.78f,.85f,.95f,verts,quads);
  if(fill>0.f)fd_rect(ui,x,y+.022f,w*fill,.014f,.03f,.45f,.85f,verts,quads);
}

static void fd_story_portrait(MasterLeagueRender *ui,const MiniStoryPlayer *p,
    float x,float y,float w,float h,GLfloat *verts,int *quads) {
  fd_art(ui,3,x,y,w,h,verts,quads);
  if(!gl.mini_story_portraits_tex) {
    ml_ui_header_icon(ui,ML_HEADER_SQUAD,x+w*.42f,y+h*.31f,h*.38f,verts,quads);
    return;
  }
  MlDraw *draw=ml_ui_draw(ui,*quads,2);
  if(!draw)return;
  const float h_px=h*screen_height*.96f,w_px=h_px;
  const float px=x*screen_width+(w*screen_width-w_px)*.5f;
  const float py=(y+h)*screen_height-h_px-3.f;
  const float u=.25f*(p->hair%MINI_STORY_HAIR_COUNT)+.0015f;
  const float v=.25f*(p->face%MINI_STORY_FACE_COUNT)+.0015f;
  const float crop=.247f;
  draw->texture=gl.mini_story_portraits_tex;
  draw->uv[0]=u;draw->uv[1]=v;draw->uv[2]=crop;draw->uv[3]=crop;
  draw->round=(RoundedRectStyle){w_px,h_px,0.f};
  *quads+=emit_image_rect_uv(px,py,w_px,h_px,u,v,u+crop,v+crop,verts+*quads*24);
}

static void fd_story_info(MasterLeagueRender *ui,const MiniStoryView *s,int promotion,
    GLfloat *verts,int *quads) {
  ml_ui_rect(ui,0,0,1,1,.018f,.05f,.14f,.65f,-1,0,1,verts,quads);
  ui->draws[ui->draw_count-1u].round.radius=0;
  fd_card(ui,.235f,.270f,.53f,.39f,0,0,verts,quads);
  fd_art(ui,promotion ? 3u : 2u,.235f,.270f,.53f,.098f,verts,quads);
  fd_center_text(ui,promotion ? "PROMOTED TO STARTER" : "STORY INFO",.26f,.320f,.48f,.040f,-1,verts,quads);
  const char *first=promotion ? "YOUR PLAYER STARTS THE NEXT MATCH" :
      s->page==MINI_STORY_SHIRT ? "CHOOSE A FREE SHIRT NUMBER" : "7 MIN MATCH  /  3 MIN TRAINING";
  const char *second=promotion ? "PLAYER CAMERA FROM KICKOFF" :
      s->page==MINI_STORY_SHIRT ? "USED NUMBERS ARE SKIPPED" : "300 EXP UNLOCKS THE STARTING SEVEN";
  fd_center_text(ui,first,.265f,.432f,.47f,.030f,-2,verts,quads);
  fd_center_text(ui,second,.265f,.489f,.47f,.029f,-2,verts,quads);
  fd_card(ui,.365f,.553f,.27f,.066f,1,0,verts,quads);
  fd_center_text(ui,"A  CONTINUE",.365f,.586f,.27f,.027f,-1,verts,quads);
}

static void fd_story_model(MasterLeagueRender *ui,const FrontdoorView *v,GLfloat *verts,int *quads) {
  fd_header(ui,"3D PLAYER PREVIEW","SAMPLE APPEARANCE",ML_HEADER_SQUAD,verts,quads);
  if(v->story_model_loading)
    fd_center_text(ui,"LOADING PLAYER",.30f,.49f,.40f,.039f,-2,verts,quads);
}

static void fd_mini_story(MasterLeagueRender *ui,const FrontdoorView *v,GLfloat *verts,int *quads) {
  const MiniStoryView *s=&v->story;
  const MiniStoryPlayer *p=&s->player;
  const char *chapter=s->day<=3u ? "DEBUT" : s->day<=6u ? "EARN YOUR PLACE" : "SEASON RUN-IN";
  const char *subtitle=s->page==MINI_STORY_CREATE ? "CREATE PLAYER" :
      s->page==MINI_STORY_SHIRT ? "SQUAD NUMBER" :
      s->page==MINI_STORY_QUESTS ? "QUESTS" :
      s->page==MINI_STORY_RECAP ? "SEASON RECAP" :
      s->page==MINI_STORY_RECEIPT ? (s->training_result ? "TRAINING RESULT" : "MATCH RESULT") : chapter;
  fd_header(ui,"BECOME FOOTBALLER",subtitle,ML_HEADER_SQUAD,verts,quads);
  if(!s->ready)fd_text(ui,"STORY PREVIEW",.73f,.083f,.155f,.029f,-1,verts,quads);
  const float y=.193f+.015f*(1.f-v->story_mix);
  const int has_profile=s->page>=MINI_STORY_HUB;
  const float portrait_height=has_profile ? .364f : .408f;
  const float profile_top=has_profile ? .402f : .445f;
  fd_card(ui,.035f,y,.307f,.642f,0,0,verts,quads);
  fd_story_portrait(ui,p,.049f,y+.021f,.279f,portrait_height,verts,quads);
  char text[80];
  if(s->club)ml_ui_image(ui,gl.badge_tex,exhibition_team_catalog_badge(s->club),
      .063f,y+.041f,.045f,.078f,verts,quads);
  if(s->page!=MINI_STORY_CREATE) {
    snprintf(text,sizeof(text),"%02u",p->shirt);
    fd_center_text(ui,text,.213f,y+.093f,.092f,.059f,-1,verts,quads);
  }
  fd_rect(ui,.049f,y+profile_top,.279f,.622f-profile_top,.923f,.954f,.983f,verts,quads);
  fd_text(ui,p->name[0] ? p->name : "YOUR PLAYER",.065f,fd_cap_top(y+profile_top+.044f,.044f),
      .247f,.044f,-2,verts,quads);
  if(has_profile) {
    static const char *const positions[]={"DEF","MID","FWD"};
    static const float colors[3][3]={{.09f,.37f,.72f},{.08f,.49f,.30f},{.68f,.13f,.22f}};
    const unsigned role=p->role%3u;
    const unsigned xp=fd_story_experience(s,v->story_mix);
    const int starter=xp>=MINI_STORY_STARTER_XP;
    const float *color=colors[role];
    const float badges=y+profile_top+.082f;
    fd_rect(ui,.065f,badges,.061f,.049f,color[0],color[1],color[2],verts,quads);
    fd_rect(ui,.132f,badges,.076f,.049f,1.f,1.f,1.f,verts,quads);
    fd_rect(ui,.214f,badges,.098f,.049f,starter ? .073f : 1.f,
        starter ? .349f : 1.f,starter ? .698f : 1.f,verts,quads);
    fd_center_text(ui,positions[role],.065f,badges+.0245f,.061f,.028f,-1,verts,quads);
    snprintf(text,sizeof(text),"%u OVR",s->overall);
    fd_center_text(ui,text,.132f,badges+.0245f,.076f,.028f,-2,verts,quads);
    fd_center_text(ui,starter ? "STARTER" : "BENCH",.214f,badges+.0245f,.098f,.027f,starter ? -1 : -2,verts,quads);
    fd_story_experience_bar(ui,xp,y+profile_top+.164f,verts,quads);
  } else {
    fd_text(ui,fd_story_roles[p->role%3u],.065f,fd_cap_top(y+.561f,.031f),
        .247f,.031f,-2,verts,quads);
  }

  if(s->page==MINI_STORY_CREATE) {
    static const char *const labels[]={"PLAYER NAME","FACE","HAIR","POSITION","HEIGHT","WEIGHT","CHOOSE CLUB"};
    for(unsigned i=0;i<7u;++i) {
      const float row_y=y+i*.094f;
      const int selected=i==s->focus,ink=selected ? -1 : -2;
      fd_card(ui,.366f,row_y,.595f,.077f,selected,0,verts,quads);
      fd_text(ui,labels[i],.389f,fd_cap_top(row_y+.0385f,.034f),.205f,.034f,ink,verts,quads);
      switch(i) {
        case 0: snprintf(text,sizeof(text),"%s",p->name[0] ? p->name : "ENTER NAME");break;
        case 1: snprintf(text,sizeof(text),"%02u  /  %02u",p->face+1u,MINI_STORY_FACE_COUNT);break;
        case 2: snprintf(text,sizeof(text),"%02u  /  %02u",p->hair+1u,MINI_STORY_HAIR_COUNT);break;
        case 3: snprintf(text,sizeof(text),"%s",fd_story_roles[p->role%3u]);break;
        case 4: snprintf(text,sizeof(text),"%u CM",p->height);break;
        case 5: snprintf(text,sizeof(text),"%u KG",p->weight);break;
        default: text[0]=0;break;
      }
      fd_center_text(ui,text,.632f,row_y+.0385f,.304f,.034f,ink,verts,quads);
    }
  } else if(s->page==MINI_STORY_SHIRT) {
    fd_art(ui,2,.366f,y,.595f,.483f,verts,quads);
    fd_center_text(ui,exhibition_team_catalog_name(s->club),.396f,y+.105f,.535f,.044f,-1,verts,quads);
    snprintf(text,sizeof(text),"<   %02u   >",p->shirt);
    fd_center_text(ui,text,.455f,y+.292f,.405f,.082f,-1,verts,quads);
    fd_card(ui,.366f,y+.528f,.595f,.114f,1,0,verts,quads);
    fd_center_text(ui,"START STORY",.366f,y+.585f,.595f,.042f,-1,verts,quads);
  } else if(s->page==MINI_STORY_HUB) {
    fd_card(ui,.366f,y,.595f,.368f,0,0,verts,quads);
    fd_art(ui,2,.366f,y,.595f,.077f,verts,quads);
    snprintf(text,sizeof(text),"MATCHDAY %u / 9",s->day);
    fd_center_text(ui,text,.396f,y+.038f,.535f,.036f,-1,verts,quads);
    for(unsigned side=0u;side<2u;++side) {
      const uint32_t team=side ? s->opponent : s->club;
      const float x=.403f+.310f*side;
      ml_ui_image(ui,gl.badge_tex,exhibition_team_catalog_badge(team),
          x+.065f,y+.111f,.077f,.136f,verts,quads);
      fd_center_text(ui,exhibition_team_catalog_name(team),x,y+.291f,.204f,.028f,-2,verts,quads);
    }
    fd_center_text(ui,"VS",.609f,y+.179f,.104f,.047f,-2,verts,quads);
    const char *actions[]={"PLAY MATCH",s->training_done ? "COMPLETED" : "TRAINING","QUESTS"};
    const uint32_t icons[]={ML_HEADER_MATCH,ML_HEADER_SQUAD,ML_HEADER_TROPHY};
    for(unsigned i=0u;i<3u;++i) {
      const float x=.366f+i*.201f;
      fd_card(ui,x,y+.404f,.193f,.238f,s->focus==i,0,verts,quads);
      ml_ui_header_icon(ui,icons[i],x+.075f,y+.447f,.075f,verts,quads);
      fd_center_text(ui,actions[i],x,y+.581f,.193f,.033f,s->focus==i ? -1 : -2,verts,quads);
    }
  } else {
    fd_card(ui,.366f,y,.595f,.642f,0,0,verts,quads);
    fd_art(ui,2,.366f,y,.595f,.085f,verts,quads);
    fd_center_text(ui,subtitle,.391f,y+.0425f,.545f,.041f,-1,verts,quads);
    if(s->page==MINI_STORY_QUESTS) {
      snprintf(text,sizeof(text),"%u %s",s->quest_goal,fd_story_actions[s->quest_action%4u]);
      fd_center_text(ui,"NEXT MATCH",.391f,y+.175f,.545f,.031f,-2,verts,quads);
      fd_center_text(ui,text,.391f,y+.232f,.545f,.046f,-2,verts,quads);
      snprintf(text,sizeof(text),"%u / %u %s",s->season_count,s->season_goal,fd_story_actions[s->season_action%4u]);
      fd_center_text(ui,"SEASON GOAL",.391f,y+.386f,.545f,.031f,-2,verts,quads);
      fd_center_text(ui,text,.391f,y+.443f,.545f,.046f,-2,verts,quads);
    } else if(s->page==MINI_STORY_RECAP) {
      snprintf(text,sizeof(text),"LEAGUE FINISH  %u / 10",s->place);
      fd_center_text(ui,text,.391f,y+.200f,.545f,.049f,-2,verts,quads);
      snprintf(text,sizeof(text),"%u GOALS   /   %u MINUTES",s->goals,s->minutes);
      fd_center_text(ui,text,.391f,y+.333f,.545f,.039f,-2,verts,quads);
      snprintf(text,sizeof(text),"%u EXP   /   %u OVR",s->xp,s->overall);
      fd_center_text(ui,text,.391f,y+.449f,.545f,.039f,-2,verts,quads);
    } else {
      snprintf(text,sizeof(text),"%u  -  %u",s->result.home_goals,s->result.away_goals);
      fd_center_text(ui,text,.391f,y+.180f,.545f,.070f,-2,verts,quads);
      snprintf(text,sizeof(text),"+%u EXP",(unsigned)(s->result.xp*v->story_mix+.5f));
      fd_center_text(ui,text,.391f,y+.307f,.545f,.058f,-2,verts,quads);
      if(s->training_result && s->result.training_attribute) {
        snprintf(text,sizeof(text),"+1 %s",fd_story_attributes[s->result.training_attribute%4u]);
        fd_center_text(ui,text,.391f,y+.466f,.545f,.038f,-2,verts,quads);
      } else if(s->result.quest_won) {
        fd_center_text(ui,"QUEST COMPLETE",.391f,y+.466f,.545f,.041f,-2,verts,quads);
      }
    }
  }
  if(v->status[0])fd_center_text(ui,v->status,.035f,.875f,.930f,.028f,-2,verts,quads);
  if(s->info || (s->promoted && (s->page==MINI_STORY_HUB || s->page==MINI_STORY_RECAP)))
    fd_story_info(ui,s,s->promoted && !s->info,verts,quads);
}
