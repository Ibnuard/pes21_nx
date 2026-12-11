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
  const unsigned level=mini_story_level(xp);
  const float fill=level==MINI_STORY_MAX_LEVEL ? 1.f :
      (float)(xp%MINI_STORY_XP_PER_LEVEL)/MINI_STORY_XP_PER_LEVEL;
  char amount[32],label[16];
  snprintf(amount,sizeof(amount),"%u EXP",xp);
  snprintf(label,sizeof(label),"LEVEL %u",level);
  const float amount_w=measure_efootball_line_mode(amount,(int)strlen(amount),
      text_h*screen_height,EFOOTBALL_FONT_BOLD,0)/screen_width;
  fd_text(ui,label,x,fd_cap_top(y,text_h),.106f,text_h,-2,verts,quads);
  fd_text(ui,amount,x+w-amount_w,fd_cap_top(y,text_h),amount_w+.001f,text_h,-2,verts,quads);
  fd_rect(ui,x,y+.022f,w,.014f,.78f,.85f,.95f,verts,quads);
  if(fill>0.f)fd_rect(ui,x,y+.022f,w*fill,.014f,.03f,.45f,.85f,verts,quads);
}

static void fd_story_quests(MasterLeagueRender *ui,const MiniStoryView *s,float y,
    GLfloat *verts,int *quads) {
  const unsigned level=mini_story_level(s->xp);
  const unsigned shown=s->focus+1u;
  const int locked=shown>level;
  char status[32];
  if(locked)snprintf(status,sizeof(status),"UNLOCKS AT LEVEL %u",shown);
  else snprintf(status,sizeof(status),"%s",shown<level ? "PAST LEVEL" : "CURRENT LEVEL");
  fd_center_text(ui,status,.391f,y+.125f,.545f,.026f,-2,verts,quads);
  for(unsigned row=0u;row<MINI_STORY_QUESTS_PER_LEVEL;++row) {
    const MiniStoryLevelQuest *quest=&s->level_quests[row];
    const float top=y+.163f+row*.150f;
    char amount[24],reward[20];
    if(locked)snprintf(amount,sizeof(amount),"TARGET %u",quest->target);
    else snprintf(amount,sizeof(amount),"%u OF %u",quest->progress,quest->target);
    snprintf(reward,sizeof(reward),"+%u EXP",quest->reward);
    fd_card(ui,.382f,top,.563f,.128f,0,0,verts,quads);
    fd_text(ui,fd_story_actions[quest->action],.403f,fd_cap_top(top+.031f,.032f),.325f,.032f,-2,verts,quads);
    fd_center_text(ui,reward,.777f,top+.031f,.149f,.032f,-2,verts,quads);
    fd_text(ui,amount,.403f,fd_cap_top(top+.081f,.026f),.123f,.026f,-2,verts,quads);
    fd_rect(ui,.534f,top+.076f,.387f,.012f,.73f,.81f,.91f,verts,quads);
    if(!locked && quest->target && quest->progress) {
      const int done=quest->progress==quest->target;
      const float fill=(float)quest->progress/quest->target;
      fd_rect(ui,.534f,top+.076f,.387f*fill,.012f,done ? .11f : .03f,
          done ? .71f : .48f,done ? .57f : .94f,verts,quads);
    }
  }
}

static void fd_story_portrait(MasterLeagueRender *ui,const MiniStoryPlayer *p,GLuint model,
    float x,float y,float w,float h,GLfloat *verts,int *quads) {
  fd_art(ui,3,x,y,w,h,verts,quads);
  if(model) {
    const float side=h*screen_height/screen_width;
    ml_ui_image(ui,model,0,x+(w-side)*.5f,y,side,h,verts,quads);
    return;
  }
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
      s->page==MINI_STORY_SHIRT ? "CHOOSE A FREE SHIRT NUMBER" :
      s->page==MINI_STORY_QUESTS ? "MATCHES AND TRAINING COUNT TOWARDS QUESTS" :
      s->page==MINI_STORY_UPGRADE ? "SPEND NX CASH TO RAISE AN ATTRIBUTE" :
      "THE CLOCK RUNS FASTER WHILE YOU ARE ON THE BENCH";
  const char *second=promotion ? "PLAYER CAMERA FROM KICKOFF" :
      s->page==MINI_STORY_SHIRT ? "USED NUMBERS ARE SKIPPED" :
      s->page==MINI_STORY_QUESTS ? "QUEST PROGRESS RESTARTS AT EACH LEVEL" :
      s->page==MINI_STORY_UPGRADE ? "WIN CUP MATCHES TO EARN NX CASH" : "CUP OPPONENTS SCALE WITH YOUR OVR";
  fd_center_text(ui,first,.265f,.432f,.47f,.030f,-2,verts,quads);
  fd_center_text(ui,second,.265f,.489f,.47f,.029f,-2,verts,quads);
  fd_card(ui,.365f,.553f,.27f,.066f,1,0,verts,quads);
  fd_center_text(ui,"A  CONTINUE",.365f,.586f,.27f,.027f,-1,verts,quads);
}

static void fd_story_slots(MasterLeagueRender *ui,const FrontdoorView *v,GLfloat *verts,int *quads) {
  const MiniStoryView *story=&v->story;
  fd_header(ui,"BECOME FOOTBALLER",story->loading_slot ? "CONTINUE" : "NEW GAME",
      ML_HEADER_SQUAD,verts,quads);
  for(unsigned i=0u;i<MINI_STORY_SLOT_COUNT;++i) {
    const float y=.256f+i*.189f;
    const int selected=i==story->focus, ink=selected ? -1 : -2;
    fd_card(ui,.180f,y,.640f,.147f,selected,0,verts,quads);
    const MiniStorySlotView *slot=&story->slots[i];
    char label[26];
    snprintf(label,sizeof(label),"SLOT %u",i+1u);
    fd_text(ui,label,.210f,fd_cap_top(y+.0735f,.032f),.110f,.032f,ink,verts,quads);
    fd_text(ui,slot->available ? slot->name : slot->occupied ? "SAVE UNAVAILABLE" : "EMPTY",
        .347f,fd_cap_top(y+(slot->available ? .054f : .0735f),.040f),.327f,.040f,ink,verts,quads);
    if(slot->available) {
      char progress[42];
      snprintf(progress,sizeof(progress),"WEEK %u    %u EXP",slot->day,slot->xp);
      fd_text(ui,progress,.348f,fd_cap_top(y+.107f,.025f),.310f,.025f,ink,verts,quads);
      ml_ui_image(ui,gl.badge_tex,exhibition_team_catalog_badge(slot->club),
          .738f,y+.038f,.047f,.079f,verts,quads);
    }
  }
  if(v->status[0] && !story->replace_confirm)
    fd_center_text(ui,v->status,.18f,.830f,.64f,.029f,-2,verts,quads);
  if(story->replace_confirm) {
    ml_ui_rect(ui,0,0,1,1,.018f,.05f,.14f,.66f,-1,0,1,verts,quads);
    ui->draws[ui->draw_count-1u].round.radius=0;
    fd_card(ui,.245f,.315f,.510f,.335f,0,0,verts,quads);
    fd_center_text(ui,"REPLACE THIS CAREER?",.265f,.388f,.47f,.046f,-2,verts,quads);
    fd_center_text(ui,"The slot updates when you start the new story.",.270f,.470f,.460f,.031f,-2,verts,quads);
    fd_card(ui,.359f,.529f,.282f,.077f,1,0,verts,quads);
    fd_center_text(ui,"CREATE PLAYER",.365f,.568f,.270f,.034f,-1,verts,quads);
  }
}

static const char *const fd_story_rounds[] = {"QUARTERFINAL", "SEMIFINAL", "FINAL"};

static float fd_story_bracket_y(float y,unsigned round,unsigned pair) {
  return y+.155f+((pair+.5f)*(1u<<round)-.5f)*.098f;
}

static void fd_story_tournament(MasterLeagueRender *ui,const MiniStoryView *s,float y,
                                GLfloat *verts,int *quads) {
  fd_card(ui,.036f,y,.928f,.642f,0,0,verts,quads);
  fd_rect(ui,.055f,y+.029f,.890f,.070f,.900f,.939f,.979f,verts,quads);
  for(unsigned round=0;round<3u;++round) {
    const float x=.055f+round*.306f;
    const int current=!s->champion && s->round==round;
    if(current)fd_rect(ui,x+.006f,y+.091f,.266f,.008f,.031f,.321f,.858f,verts,quads);
    fd_center_text(ui,fd_story_rounds[round],x,y+.059f,.278f,.028f,-2,verts,quads);
  }
  for(unsigned round=0;round<2u;++round) {
    const float start=.333f+round*.306f,end=start+.028f,spine=start+.013f;
    for(unsigned pair=0;pair<(2u>>round);++pair) {
      const float top=fd_story_bracket_y(y,round,pair*2u);
      const float bottom=fd_story_bracket_y(y,round,pair*2u+1u);
      fd_rect(ui,start,top,.014f,.003f,.62f,.72f,.84f,verts,quads);
      fd_rect(ui,start,bottom,.014f,.003f,.62f,.72f,.84f,verts,quads);
      fd_rect(ui,spine,top,.002f,bottom-top,.62f,.72f,.84f,verts,quads);
      fd_rect(ui,spine,(top+bottom)*.5f,end-spine,.003f,.62f,.72f,.84f,verts,quads);
    }
  }
  unsigned index=0u;
  for(unsigned round=0;round<3u;++round) {
    const float x=.055f+round*.306f;
    for(unsigned pair=0;pair<(4u>>round);++pair) {
      const CupFixture *f=&s->bracket[index++];
      const float row=fd_story_bracket_y(y,round,pair)-.040f;
      const int active=s->club && !f->complete && (f->home==s->club || f->away==s->club);
      if(active)fd_card(ui,x,row,.278f,.083f,1,0,verts,quads);
      else fd_rect(ui,x,row,.278f,.083f,.932f,.957f,.983f,verts,quads);
      fd_rect(ui,x+.010f,row+.041f,.257f,.0016f,active ? .38f : .79f,
          active ? .56f : .85f,active ? .85f : .92f,verts,quads);
      const uint32_t teams[]={f->home,f->away};
      const unsigned goals[]={f->home_goals,f->away_goals};
      for(unsigned side=0;side<2u;++side) {
        const float line=row+.005f+side*.041f;
        const int winner=f->complete && f->winner==teams[side];
        const int ink=active ? -1 : -2;
        if(winner)fd_rect(ui,x+.003f,line,.003f,.030f,.035f,.466f,.778f,verts,quads);
        if(teams[side])ml_ui_image(ui,gl.badge_tex,exhibition_team_catalog_badge(teams[side]),
            x+.013f,line,.020f,.032f,verts,quads);
        fd_text(ui,teams[side] ? exhibition_team_catalog_name(teams[side]) : "TO BE DECIDED",
            x+.044f,line+.002f,.172f,.026f,ink,verts,quads);
        if(f->complete) {
          char score[12];
          snprintf(score,sizeof(score),"%u",goals[side]);
          fd_center_text(ui,score,x+.232f,line+.016f,.044f,.026f,ink,verts,quads);
          if(winner && (f->reserved&CUP_DECIDED_PENALTIES))
            fd_text(ui,"PK",x+.210f,line+.006f,.026f,.020f,ink,verts,quads);
        }
      }
    }
  }
  fd_rect(ui,.055f,y+.511f,.890f,.002f,.78f,.84f,.91f,verts,quads);
  if(s->champion) {
    ml_ui_image(ui,gl.badge_tex,exhibition_team_catalog_badge(s->champion),
        .065f,y+.536f,.046f,.078f,verts,quads);
    fd_text(ui,"CHAMPION",.125f,y+.535f,.472f,.022f,-2,verts,quads);
    fd_text(ui,exhibition_team_catalog_name(s->champion),.125f,y+.570f,.472f,.039f,-2,verts,quads);
  } else {
    char week[24],seed[28];
    snprintf(week,sizeof(week),"WEEK %u",s->day);
    snprintf(seed,sizeof(seed),"SEEDED AT %u OVR",s->seed_ovr);
    fd_text(ui,week,.061f,y+.533f,.515f,.034f,-2,verts,quads);
    fd_text(ui,seed,.061f,y+.579f,.515f,.024f,-2,verts,quads);
  }
  fd_card(ui,.666f,y+.542f,.277f,.076f,1,0,verts,quads);
  fd_center_text(ui,s->champion ? "START NEXT WEEK" : "PLAY MATCH",.675f,y+.581f,.259f,.033f,-1,verts,quads);
}

static void fd_story_upgrade(MasterLeagueRender *ui,const MiniStoryView *s,float y,
                             GLfloat *verts,int *quads) {
  static const char *const effects[MINI_STORY_RATING_COUNT]={
    "Win the ball with cleaner tackles.",
    "Make ground passes more accurate.",
    "Finish chances with more accuracy.",
    "Run faster at full sprint.",
    "Reach top speed sooner.",
    "Hold your ground in duels.",
    "Keep your legs fresh for longer.",
    "Bring the ball under control faster."
  };
  fd_card(ui,.036f,y,.546f,.642f,0,0,verts,quads);
  fd_rect(ui,.053f,y+.026f,.512f,.064f,.892f,.935f,.976f,verts,quads);
  fd_text(ui,"ATTRIBUTE",.071f,y+.044f,.210f,.027f,-2,verts,quads);
  fd_center_text(ui,"RATING",.463f,y+.058f,.088f,.027f,-2,verts,quads);
  for(unsigned i=0;i<MINI_STORY_RATING_COUNT;++i) {
    const float row=y+.097f+i*.064f;
    const int selected=s->focus==i,ink=selected ? -1 : -2;
    if(selected)fd_card(ui,.054f,row,.510f,.057f,1,0,verts,quads);
    else if(i%2u==0u)fd_rect(ui,.054f,row,.510f,.057f,.952f,.968f,.989f,verts,quads);
    fd_text(ui,mini_story_rating_label(i),.071f,row+.013f,.221f,.029f,ink,verts,quads);
    char value[12];
    snprintf(value,sizeof(value),"%u",s->ratings[i]);
    fd_center_text(ui,value,.467f,row+.028f,.080f,.036f,ink,verts,quads);
    fd_rect(ui,.307f,row+.025f,.148f,.008f,.73f,.80f,.90f,verts,quads);
    fd_rect(ui,.307f,row+.025f,.148f*s->ratings[i]/99.f,.008f,.14f,.54f,.94f,verts,quads);
  }
  const unsigned focus=s->focus%MINI_STORY_RATING_COUNT;
  const unsigned cost=s->costs[focus],rating=s->ratings[focus];
  fd_card(ui,.605f,y,.359f,.642f,0,0,verts,quads);
  fd_art(ui,2,.605f,y,.359f,.091f,verts,quads);
  fd_text(ui,mini_story_rating_label(focus),.628f,y+.026f,.312f,.037f,-1,verts,quads);
  fd_text(ui,effects[focus],.628f,y+.111f,.310f,.024f,-2,verts,quads);
  char amount[32];
  fd_rect(ui,.628f,y+.180f,.310f,.146f,.909f,.947f,.989f,verts,quads);
  fd_center_text(ui,"CURRENT",.635f,y+.209f,.136f,.023f,-2,verts,quads);
  snprintf(amount,sizeof(amount),"%u",rating);
  fd_center_text(ui,amount,.635f,y+.271f,.136f,.068f,-2,verts,quads);
  if(cost) {
    fd_center_text(ui,">",.764f,y+.269f,.039f,.039f,-2,verts,quads);
    fd_center_text(ui,"UPGRADED",.797f,y+.209f,.136f,.023f,-2,verts,quads);
    snprintf(amount,sizeof(amount),"%u",rating+1u);
    fd_center_text(ui,amount,.797f,y+.271f,.136f,.068f,-2,verts,quads);
  } else fd_center_text(ui,"MAXIMUM",.794f,y+.256f,.136f,.027f,-2,verts,quads);
  fd_text(ui,"BALANCE",.628f,y+.354f,.105f,.024f,-2,verts,quads);
  snprintf(amount,sizeof(amount),"%u NX CASH",s->cash);
  fd_center_text(ui,amount,.751f,y+.367f,.185f,.028f,-2,verts,quads);
  fd_rect(ui,.628f,y+.401f,.310f,.002f,.78f,.84f,.91f,verts,quads);
  if(cost) {
    fd_text(ui,"COST",.628f,y+.425f,.105f,.024f,-2,verts,quads);
    snprintf(amount,sizeof(amount),"%u NX CASH",cost);
    fd_center_text(ui,amount,.751f,y+.438f,.185f,.028f,-2,verts,quads);
  }
  const int affordable=cost && cost<=s->cash;
  fd_card(ui,.628f,y+.530f,.310f,.081f,affordable,0,verts,quads);
  fd_center_text(ui,affordable ? "UPGRADE" : cost ? "INSUFFICIENT NX CASH" : "MAXIMUM RATING",
      .642f,y+.571f,.282f,.030f,affordable ? -1 : -2,verts,quads);
}

static void fd_mini_story(MasterLeagueRender *ui,const FrontdoorView *v,GLfloat *verts,int *quads) {
  const MiniStoryView *s=&v->story;
  if(s->page==MINI_STORY_SLOTS) {
    fd_story_slots(ui,v,verts,quads);
    return;
  }
  const MiniStoryPlayer *p=&s->player;
  const char *subtitle=s->page==MINI_STORY_CREATE ? "CREATE PLAYER" :
      s->page==MINI_STORY_SHIRT ? "CHOOSE YOUR SHIRT NUMBER" :
      s->page==MINI_STORY_QUESTS ? "QUESTS" :
      s->page==MINI_STORY_TOURNAMENT ? "WEEKLY TOURNAMENT" :
      s->page==MINI_STORY_UPGRADE ? "UPGRADE" :
      s->page==MINI_STORY_RECAP ? "SEASON RECAP" :
      s->page==MINI_STORY_RECEIPT ? (s->training_result ? "TRAINING RESULT" : "MATCH RESULT") : "PLAYER HUB";
  fd_header(ui,"BECOME FOOTBALLER",subtitle,ML_HEADER_SQUAD,verts,quads);
  if(!s->ready)fd_text(ui,"STORY PREVIEW",.73f,.083f,.155f,.029f,-1,verts,quads);
  const float y=.193f+.015f*(1.f-v->story_mix);
  if(s->page==MINI_STORY_TOURNAMENT || s->page==MINI_STORY_UPGRADE) {
    if(s->page==MINI_STORY_TOURNAMENT)fd_story_tournament(ui,s,y,verts,quads);
    else fd_story_upgrade(ui,s,y,verts,quads);
    if(v->status[0])fd_center_text(ui,v->status,.035f,.875f,.930f,.028f,-2,verts,quads);
    if(s->info)fd_story_info(ui,s,0,verts,quads);
    return;
  }
  const int has_profile=s->page>=MINI_STORY_HUB;
  const float portrait_height=has_profile ? .364f : .408f;
  const float profile_top=has_profile ? .402f : .445f;
  fd_card(ui,.035f,y,.307f,.642f,0,0,verts,quads);
  fd_story_portrait(ui,p,v->story_portrait_texture,.049f,y+.021f,.279f,portrait_height,verts,quads);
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
        case MINI_STORY_CREATE_FACE: snprintf(text,sizeof(text),"%02u OF %02u",p->face+1u,
            s->face_count ? s->face_count : MINI_STORY_FACE_COUNT);break;
        case MINI_STORY_CREATE_HAIR: snprintf(text,sizeof(text),"%02u OF %02u",p->hair+1u,
            s->hair_count ? s->hair_count : MINI_STORY_HAIR_COUNT);break;
        case 3: snprintf(text,sizeof(text),"%s",fd_story_roles[p->role%3u]);break;
        case 4: snprintf(text,sizeof(text),"%u CM",p->height);break;
        case 5: snprintf(text,sizeof(text),"%u KG",p->weight);break;
        default: text[0]=0;break;
      }
      fd_center_text(ui,text,.632f,row_y+.0385f,.304f,.034f,ink,verts,quads);
      if(selected && i>=MINI_STORY_CREATE_FACE && i<=5u) {
        const float h=.040f,w=h*screen_height/screen_width;
        ml_ui_image(ui,switch_button_texture("LEFT"),0,.656f,row_y+.0185f,w,h,verts,quads);
        ml_ui_image(ui,switch_button_texture(">"),0,.910f-w,row_y+.0185f,w,h,verts,quads);
      }
    }
  } else if(s->page==MINI_STORY_SHIRT) {
    fd_art(ui,2,.366f,y,.595f,.483f,verts,quads);
    fd_center_text(ui,"SELECT SHIRT NUMBER",.396f,y+.094f,.535f,.048f,-1,verts,quads);
    fd_center_text(ui,exhibition_team_catalog_name(s->club),.396f,y+.158f,.535f,.032f,-1,verts,quads);
    snprintf(text,sizeof(text),"%02u",p->shirt);
    fd_center_text(ui,text,.488f,y+.325f,.351f,.112f,-1,verts,quads);
    const float arrow_h=.064f, arrow_w=arrow_h*screen_height/screen_width;
    ml_ui_image(ui,switch_button_texture("LEFT"),0,.526f,y+.293f,arrow_w,arrow_h,verts,quads);
    ml_ui_image(ui,switch_button_texture(">"),0,.766f,y+.293f,arrow_w,arrow_h,verts,quads);
    fd_card(ui,.366f,y+.528f,.595f,.114f,1,0,verts,quads);
    fd_center_text(ui,"START STORY",.366f,y+.585f,.595f,.042f,-1,verts,quads);
  } else if(s->page==MINI_STORY_HUB) {
    fd_card(ui,.366f,y,.595f,.368f,0,0,verts,quads);
    fd_art(ui,2,.366f,y,.595f,.077f,verts,quads);
    snprintf(text,sizeof(text),"WEEK %u",s->day);
    fd_text(ui,text,.389f,fd_cap_top(y+.038f,.034f),.244f,.034f,-1,verts,quads);
    snprintf(text,sizeof(text),"%u NX CASH",s->cash);
    fd_center_text(ui,text,.706f,y+.038f,.229f,.034f,-1,verts,quads);
    for(unsigned side=0u;s->opponent && side<2u;++side) {
      const uint32_t team=side ? s->opponent : s->club;
      const float x=.403f+.310f*side;
      ml_ui_image(ui,gl.badge_tex,exhibition_team_catalog_badge(team),
          x+.065f,y+.111f,.077f,.136f,verts,quads);
      fd_center_text(ui,exhibition_team_catalog_name(team),x,y+.291f,.204f,.028f,-2,verts,quads);
    }
    if(s->opponent) {
      static const char *const levels[] = {"", "", "REGULAR", "PROFESSIONAL", "TOP PLAYER", "SUPERSTAR", "LEGEND"};
      fd_center_text(ui,"VS",.609f,y+.175f,.104f,.047f,-2,verts,quads);
      if(s->difficulty < sizeof(levels)/sizeof(levels[0]))
        fd_center_text(ui,levels[s->difficulty],.573f,y+.238f,.178f,.024f,-2,verts,quads);
    }
    else {
      ml_ui_header_icon_ink(ui,ML_HEADER_TROPHY,.625f,y+.107f,.109f,-2,verts,quads);
      fd_center_text(ui,s->champion==s->club ? "WEEKLY CHAMPION" : "WEEK COMPLETE",
          .389f,y+.281f,.549f,.043f,-2,verts,quads);
    }
    const char *actions[]={"TOURNAMENT",s->training_done ? "TRAINED" : "TRAINING","UPGRADE","QUESTS"};
    const uint32_t icons[]={ML_HEADER_TROPHY,ML_HEADER_TRAINING,ML_HEADER_UPGRADE,ML_HEADER_QUESTS};
    for(unsigned i=0u;i<4u;++i) {
      const float x=.366f+i*.150f;
      fd_card(ui,x,y+.404f,.145f,.238f,s->focus==i,0,verts,quads);
      ml_ui_header_icon_ink(ui,icons[i],x+.046f,y+.450f,.075f,s->focus==i ? -1 : -2,verts,quads);
      fd_center_text(ui,actions[i],x,y+.581f,.145f,.029f,s->focus==i ? -1 : -2,verts,quads);
    }
  } else {
    fd_card(ui,.366f,y,.595f,.642f,0,0,verts,quads);
    fd_art(ui,2,.366f,y,.595f,.085f,verts,quads);
    snprintf(text,sizeof(text),"%s",subtitle);
    if(s->page==MINI_STORY_QUESTS)snprintf(text,sizeof(text),"LEVEL %u QUESTS",s->focus+1u);
    fd_center_text(ui,text,.391f,y+.0425f,.545f,.041f,-1,verts,quads);
    if(s->page==MINI_STORY_QUESTS) {
      fd_story_quests(ui,s,y,verts,quads);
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
      } else if(!s->training_result) {
        snprintf(text,sizeof(text),"+%u NX CASH",s->prize);
        fd_center_text(ui,text,.391f,y+.449f,.545f,.046f,-2,verts,quads);
      }
      if(s->quest_reward_xp) {
        snprintf(text,sizeof(text),"QUEST REWARDS  +%u EXP",s->quest_reward_xp);
        fd_center_text(ui,text,.391f,y+.548f,.545f,.032f,-2,verts,quads);
      }
    }
  }
  if(v->status[0])fd_center_text(ui,v->status,.035f,.875f,.930f,.028f,-2,verts,quads);
  if(s->info || (s->promoted && (s->page==MINI_STORY_HUB || s->page==MINI_STORY_RECAP)))
    fd_story_info(ui,s,s->promoted && !s->info,verts,quads);
}
