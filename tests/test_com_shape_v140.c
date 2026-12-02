/* Production policy tests. Native geometry/publication are separately executed
 * from the optional owned library by test_com_mark[_hard]_v140.py. */
#define main earlier_main
#include "test_com_defence_v131.c"
#undef main

static unsigned char movement[22][0x570], input[0x50];
static float ball_pos[3];
static unsigned mark_calls, set_calls, original_calls, current_owner;
static com_defence_vector goal;
static int instruction_result;
static void number(void *p, unsigned offset, float value) { memcpy((char *)p + offset, &value, 4); }
static void position(unsigned p, float x, float z) {
  number(movement[p], 0x55c, x); number(movement[p], 0x564, z);
}
static const void *get_move(const void *g, unsigned p) { assert(g == global); return movement[p]; }
static uint32_t get_owner(const void *r, int kind) { assert(r == input && !kind); return current_owner; }
static const float *get_ball(const void *b) { assert(b == ball_pos); return b; }
static com_defence_vector get_goal(const void *r, unsigned side) { assert(r == input && side == 1); return goal; }
static void set_mark(void *t, unsigned o, unsigned target) {
  assert(t == write_away && o < 11 && target < 11); ++mark_calls;
  word(t, 0x558 + o*4, target);
}
static void set_action(void *t, unsigned o, unsigned kind) {
  assert(t == write_away && kind == 54); ++set_calls; word(t, 0xa2a0 + o*4, kind);
}
static int instruction(const void *r, unsigned side, unsigned kind, unsigned target) {
  (void)r; (void)side; (void)kind; (void)target; return instruction_result;
}
static unsigned bits(unsigned value) { unsigned n=0; while(value) { n+=value&1; value>>=1; } return n; }
static void update_positions(void *self, const void *i, void *t, unsigned period, unsigned phase) {
  assert(self == (void *)123 && i == input && (t == write_away || t == write_home));
  assert(period == 4 && phase == 3); ++original_calls;
  if (com_defence_mark_scope) {
    assert(t == write_away && com_defence_mark_team == t);
    for (unsigned target=0; target<11; ++target) if (com_defence_mark_scope & (1u << target)) {
      unsigned actor = com_defence_mark_scope_actors[target];
      assert(com_defence_mark_pair(t, target, actor));
      for (unsigned c=0; c<3; ++c)
        assert(com_defence_hard_at(com_defence_hard_callers[c], input, 1, 14, target));
      /* New write pairs must not leak into published read consumer. */
      if (!com_defence_mark_pair(away, target, actor))
        assert(!com_defence_hard_at(com_defence_hard_callers[3], input, 1, 14, target));
    }
  }
}
static void start(unsigned level, float sign, float scale) {
  setup(); memset(input, 0, sizeof(input)); memset(movement, 0, sizeof(movement));
  memset(ball_pos, 0, sizeof(ball_pos)); mark_calls=set_calls=original_calls=0; current_owner=4;
  instruction_result=0;
  for (unsigned p=0; p<22; ++p) {
    match_info[0x1708+p]=1;
    position(p, sign * -30 * scale, 25 * scale);
  }
  for (unsigned o=0; o<11; ++o) {
    word(home, 0x4c00+o*4, o ? 2 : 0);
    word(away, 0x4c00+o*4, o ? 2 : 0);
    word(away, 0xa2a0+o*4, 50);
    word(away, 0x558+o*4, 255);
  }
  position(4,0,0); position(15,sign*2*scale,0); position(16,sign*6*scale,0);
  position(7,sign*20*scale,-8*scale); position(8,sign*22*scale,0); position(9,sign*20*scale,9*scale);
  position(17,sign*24*scale,-8*scale); position(18,sign*26*scale,0); position(19,sign*24*scale,9*scale);
  position(20,sign*44*scale,26*scale); position(21,sign*44*scale,-26*scale);
  word(away,0xa294,level); word(away,0x7c,15); word(away,0x78,255); word(away,0xa2a0+4*4,58);
  pointer(input,0,input); word(input,0x10,1); pointer(global,0x90,ball_pos);
  goal=(com_defence_vector){sign*52.5f*scale,0,0};
  com_defence_get_move=get_move; com_defence_get_carrier=get_owner; com_defence_get_ball_position=get_ball;
  com_defence_get_goal=get_goal; com_defence_set_mark=set_mark; com_defence_set_action=set_action;
  com_defence_marks_original=update_positions; com_defence_instruction_original=instruction;
  com_defence_marks_caller=0x6372f04;
  const uintptr_t callers[]={0x6388f1c,0x6388ffc,0x638b714,0x641a1b4};
  memcpy(com_defence_hard_callers,callers,sizeof(callers));
  com_defence_pressure_player=15; com_defence_pressure_carrier=4;
  memcpy(write_away,away,sizeof(away)); memcpy(write_home,home,sizeof(home));
}
static void run(void) {
  memcpy(write_away,away,sizeof(away));
  com_defence_marks_at(com_defence_marks_caller,(void *)123,input,write_away,4,3);
}
static void test_shape(void) {
  for(unsigned level=0;level<=600;level+=100) for(unsigned flip=0;flip<2;++flip) for(unsigned mini=0;mini<2;++mini) {
    start(level,flip ? -1 : 1,mini ? .6f : 1.f);
    unsigned char before[sizeof(away)]; memcpy(before,away,sizeof(away));
    run();
    const unsigned limit=1+level/200;
    const unsigned expected=level>=300 ? (limit < 3 ? limit : 3) : 0;
    const unsigned tight=level>=400 ? expected : 0;
    assert(mark_calls==expected && set_calls==expected && original_calls==1);
    assert(bits(com_defence_mark_targets)==tight);
    assert(!memcmp(before,away,sizeof(away)));
    for(unsigned t=0;t<11;++t)
      assert(!com_defence_hard_at(0x641a1b4,input,1,14,t)); /* write plan is not a read pair */
    assert(com_defence_u32(write_away,0xa2a0+4*4)==58); /* original presser */
    assert(com_defence_u32(write_away,0xa2a0+5*4)==50); /* spare native cover */
    assert(!com_defence_mark_team && !com_defence_mark_scope && !com_defence_mark_scope_actors);
    memcpy(away,write_away,sizeof(away));
    for(unsigned t=0;t<11;++t) {
      assert(!!com_defence_hard_at(0x641a1b4,input,1,14,t)==!!(com_defence_mark_targets&(1u<<t)));
      assert(!com_defence_hard_at(0x638b714,input,1,14,t)); /* no write scope */
    }
  }
}
static void test_mark_guards(void) {
  for(unsigned gate=0;gate<22;++gate) {
    start(600,1,1);
    switch(gate) {
      case 0: armed=0; break; case 1: active=0; break; case 2: two_player=1; break;
      case 3: word(match_info,0x116c,2); break; case 4: away[0x255]=1; break;
      case 5: away[0xa29c]=1; break; case 6: word(away,0xa294,601); break;
      case 7: case 9: case 10: continue; /* Native primary independence below. */
      case 8: current_owner=5; break; case 11: goal.x=NAN; break;
      case 12: goal.x=100; break; case 13: ball_pos[0]=4; break;
      case 14: ball_pos[1]=3; break; case 15: word(input,0x10,0); break;
      case 16: live_away=foreign; break; case 17: com_defence_team_ai[0]=write_away; break;
      case 18: current_owner=15; break; case 19: match_info[0x1708+4]=0; break;
      case 20: position(4,-20,0); ball_pos[0]=-20; break;
      case 21: com_defence_prepare_match(); break;
    }
    run(); assert(!mark_calls && !set_calls && original_calls==1);
  }
  start(600,1,1);
  com_defence_marks_at(0x6372f00,(void *)123,input,write_away,4,3); assert(!mark_calls && original_calls==1);
  com_defence_marks_at(0x6372f04,(void *)123,input,write_home,4,3); assert(!mark_calls && original_calls==2);
  const unsigned protected[]={48,49,51,52,53,58,59,60,61,105,106,107,121};
  for(unsigned k=0;k<sizeof(protected)/sizeof(*protected);++k) {
    start(600,1,1);
    for(unsigned p=17;p<=19;++p) word(away,0xa2a0+(p-11)*4,protected[k]);
    run(); assert(!mark_calls);
  }
  for(unsigned gate=0;gate<4;++gate) {
    start(600,1,1);
    for(unsigned p=17;p<=19;++p) {
      if(gate==0) word(away,0xb748+(p-11)*4,36);
      if(gate==1) word(away,0xb748+(p-11)*4,43);
      if(gate==2) word(away,0x4c00+(p-11)*4,0);
      if(gate==3) match_info[0x1708+p]=0;
    }
    run(); assert(!mark_calls);
  }
  /* No goal-side cover available: preserve native duties in both directions. */
  for(unsigned flip=0;flip<2;++flip) {
    const float sign=flip ? -1.f : 1.f;
    start(600,sign,1);
    for(unsigned p=11;p<22;++p) if(p!=15) position(p,-sign*2,0);
    run(); assert(!mark_calls);
  }
}
static void test_independent_marking(void) {
  for (unsigned level=0; level<=600; level+=100) {
    start(level, 1, 1);
    position(4, 14, 0);
    ball_pos[0]=14;
    position(15, 16, 0);
    position(16, 19, 0);
    com_defence_pressure_player=UINT32_MAX;
    com_defence_pressure_carrier=UINT32_MAX;
    word(away, 0x7c, 255);
    word(away, 0xa2a0+4*4, 49); /* Native tackler cannot be recruited. */
    run();
    const unsigned limit=1+level/200;
    assert(mark_calls==(limit < 3 ? limit : 3));
    assert(com_defence_u32(write_away, 0xa2a0+4*4)==49);
    assert(com_defence_u32(write_away, 0xa2a0+5*4)==50);
    assert(com_defence_u32(write_away, 0x7c)==255);
    assert((com_defence_mark_targets != 0) == (level>=400));
    memcpy(away, write_away, sizeof(away));
    assert(!!com_defence_hard_at(0x641a1b4,input,1,14,8)==(level>=400));
  }
}
static void test_pairs_and_publication(void) {
  start(600,1,1);
  word(away,0x558+6*4,7); /* keep existing unique eligible marker17 */
  run(); assert(com_defence_mark_actors[7]==17); memcpy(away,write_away,sizeof(away));
  assert(com_defence_hard_at(0x641a1b4,input,1,14,7));
  for(unsigned gate=0;gate<12;++gate) {
    memcpy(away,write_away,sizeof(away)); current_owner=4; two_player=0;
    switch(gate) {
      case 0: word(away,0x558+7*4,7); break; /* duplicate owner */
      case 1: word(away,0x558+6*4,8); break; /* stale pair */
      case 2: word(away,0xa2a0+6*4,49); break;
      case 3: word(away,0xb748+6*4,43); break;
      case 4: current_owner=5; break;
      case 5: two_player=1; break;
      case 6: word(away,0xa294,300); break;
      case 7: word(match_info,0x116c,2); break;
      case 8: assert(!com_defence_hard_at(0x641a1b4,input,0,14,7)); continue;
      case 9: assert(!com_defence_hard_at(0x641a1b4,input,1,13,7)); continue;
      case 10: assert(!com_defence_hard_at(0x641a1b0,input,1,14,7)); continue;
      case 11: assert(!com_defence_hard_at(0x641a1b4,input,1,14,255)); continue;
    }
    assert(!com_defence_hard_at(0x641a1b4,input,1,14,7));
    word(match_info,0x116c,1);
  }
  /* Reserve/primary/protected ownership and duplicate native marks are not
   * reassigned; a target-only instruction cannot affect those other actors. */
  const unsigned owner_orders[]={4,5,9};
  for(unsigned mode=0;mode<4;++mode) {
    start(600,1,1);
    if(mode<3) { word(away,0x558+owner_orders[mode]*4,7); if(mode==2) word(away,0xa2a0+9*4,49); }
    else { word(away,0x558+6*4,7); word(away,0x558+7*4,7); }
    run(); assert(!(com_defence_mark_targets&(1u<<7)));
  }
  /* Actor/target eligibility can change between geometry and consumption. */
  for(unsigned gate=0;gate<7;++gate) {
    start(600,1,1); run(); memcpy(away,write_away,sizeof(away));
    const unsigned actor=com_defence_mark_actors[7]; assert(actor<22);
    switch(gate) {
      case 0: match_info[0x1708+actor]=0; break;
      case 1: match_info[0x1708+7]=0; break;
      case 2: word(away,0x4c00+(actor-11)*4,0); break;
      case 3: word(home,0x4c00+7*4,0); break;
      case 4: word(away,0x7c,actor); break;
      case 5: word(away,0x78,actor); break;
      case 6: word(cursors,0x20,actor); cursors[0xd]=0; break;
    }
    assert(!com_defence_hard_at(0x641a1b4,input,1,14,7));
  }
  start(600,1,1); run(); com_defence_prepare_match();
  assert(!com_defence_mark_targets && com_defence_mark_carrier==UINT32_MAX && !com_defence_mark_reports);
  instruction_result=1; assert(com_defence_instruction(input,0,13,255)); /* native result retained */
  instruction_result=0; assert(!com_defence_instruction(input,0,13,255));
}
int main(void) {
  test_shape(); test_mark_guards(); test_independent_marking(); test_pairs_and_publication();
  puts("COM v140 shape policy: pass"); return 0;
}
