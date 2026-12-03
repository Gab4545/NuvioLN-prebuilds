/* nvcache <fontdir> <file.ass>...: mid-playback setting changes on ONE renderer
 * (what the app does) must give the same frames as a fresh renderer with that
 * setting from the start. Checks dialogue opacity, nv_sign flips with
 * skip-dialogue, split pass toggling, and split merge keys on cached frames. */
#include <ass/ass.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W 1280
#define H 720
static uint64_t fnv(uint64_t h,const void*p,size_t n){const unsigned char*b=p;while(n--){h^=*b++;h*=1099511628211ULL;}return h;}
static uint64_t hf(ASS_Image*img,int keys){uint64_t h=1469598103934665603ULL;for(;img;img=img->next){int hd[5]={img->w,img->h,img->dst_x,img->dst_y,(int)img->color};h=fnv(h,hd,sizeof hd);
  if(keys){unsigned long long k=ass_nv_image_key(img);h=fnv(h,&k,8);}for(int y=0;y<img->h;y++)h=fnv(h,img->bitmap+(size_t)y*img->stride,img->w);}return h;}
static void fonts(ASS_Library*l,const char*d){DIR*D=opendir(d);struct dirent*e;while((e=readdir(D))){size_t n=strlen(e->d_name);if(n<5||strcmp(e->d_name+n-4,".ttf"))continue;char p[4096];snprintf(p,sizeof p,"%s/%s",d,e->d_name);FILE*f=fopen(p,"rb");fseek(f,0,SEEK_END);long z=ftell(f);fseek(f,0,SEEK_SET);char*b=malloc(z);if(fread(b,1,z,f)==(size_t)z)ass_add_font(l,e->d_name,b,z);free(b);fclose(f);}closedir(D);}
static void quiet(int a,const char*b,va_list c,void*d){(void)a;(void)b;(void)c;(void)d;}
static ASS_Renderer*mk(ASS_Library*l){ASS_Renderer*r=ass_renderer_init(l);ass_set_frame_size(r,W,H);ass_set_storage_size(r,W,H);ass_set_fonts(r,NULL,"Roboto",ASS_FONTPROVIDER_NONE,NULL,0);return r;}
typedef struct{int alpha,sign,skip,pass;}Cfg;
static void apply(ASS_Renderer*r,ASS_Track*t,Cfg c){ass_nv_set_dialogue_alpha(r,c.alpha);ass_nv_set_skip_dialogue(r,c.skip);ass_nv_set_split(r,c.pass,0);for(int i=0;i<t->n_events;i++)t->events[i].nv_sign=c.sign;}
static long long endms(ASS_Track*t){long long e=0;for(int i=0;i<t->n_events;i++){long long x=t->events[i].Start+t->events[i].Duration;if(x>e)e=x;}return e;}
/* frame f of the fresh run under c */
static uint64_t fresh(ASS_Library*l,const char*fn,Cfg c,long long tm){ASS_Renderer*r=mk(l);ASS_Track*t=ass_read_file(l,(char*)fn,NULL);apply(r,t,c);
  /* replay the same grid up to tm: collision memory depends on what was shown */
  for(long long x=0;x<tm;x+=42)ass_render_frame(r,t,x,NULL);
  uint64_t h=hf(ass_render_frame(r,t,tm,NULL),1);ass_free_track(t);ass_renderer_done(r);return h;}
int main(int argc,char**argv){
  ASS_Library*l=ass_library_init();ass_set_message_cb(l,quiet,NULL);fonts(l,argv[1]);int bad=0,checks=0;
  Cfg seq[]={{255,0,0,0},{127,0,0,0},{255,0,0,0},{255,0,1,0},{255,1,1,0},{255,-1,1,0},{60,1,0,0},{60,-1,0,0},{255,0,0,1},{255,0,0,2},{255,0,0,0},{127,0,0,1},{127,0,0,2}};
  int ns=sizeof seq/sizeof*seq;
  for(int fi=2;fi<argc;fi++){
    ASS_Renderer*r=mk(l);ASS_Track*t=ass_read_file(l,argv[fi],NULL);long long end=endms(t);int d=0,n=0;
    /* play the track; switch setting every 6 frames, as the app would from its menu */
    for(long long tm=0,f=0;tm<=end;tm+=42,f++){
      Cfg c=seq[(f/6)%ns];apply(r,t,c);
      uint64_t a=hf(ass_render_frame(r,t,tm,NULL),1);
      if(f%3==2){uint64_t b=fresh(l,argv[fi],c,tm);n++;if(a!=b){d++;if(d<=5)fprintf(stderr,"  DIFF %s t=%lld cfg alpha=%d sign=%d skip=%d pass=%d\n",argv[fi],tm,c.alpha,c.sign,c.skip,c.pass);}}
    }
    printf("%s: %d checked frames, %d differ\n",strrchr(argv[fi],'/')?strrchr(argv[fi],'/')+1:argv[fi],n,d);bad+=d;checks+=n;
    ass_free_track(t);ass_renderer_done(r);
  }
  printf("RESULT: %s (%d frames)\n",bad?"STALE FRAMES":"mid-playback changes match fresh renderers",checks);
  ass_library_done(l);return bad!=0;}
