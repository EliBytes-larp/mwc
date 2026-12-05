#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <cstdlib>
extern "C"{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

int main(int c,char**v){
    if(c<2)return 1;
    AVFormatContext*fc=0;
    AVDictionary*o=0;
    av_dict_set(&o,"probesize","32k",0);
    av_dict_set(&o,"analyzeduration","0",0);
    if(avformat_open_input(&fc,v[1],0,&o)<0)return 1;
    av_dict_free(&o);
    if(avformat_find_stream_info(fc,0)<0)return 1;
    int si=av_find_best_stream(fc,AVMEDIA_TYPE_VIDEO,-1,-1,0,0);
    if(si<0)return 1;
    AVCodecParameters*cp=fc->streams[si]->codecpar;
    const AVCodec*co=avcodec_find_decoder(cp->codec_id);
    if(!co)return 1;
    AVCodecContext*cc=avcodec_alloc_context3(co);
    avcodec_parameters_to_context(cc,cp);
    if(avcodec_open2(cc,co,0)<0)return 1;
    Display*d=XOpenDisplay(0);
    if(!d)return 1;
    int s=DefaultScreen(d),w=DisplayWidth(d,s),h=DisplayHeight(d,s);
    Window r=RootWindow(d,s);
    XImage*im=XCreateImage(d,DefaultVisual(d,s),DefaultDepth(d,s),ZPixmap,0,(char*)malloc(w*h*4),w,h,32,0);
    Pixmap pm=XCreatePixmap(d,r,w,h,DefaultDepth(d,s));
    GC gc=XCreateGC(d,pm,0,0);
    SwsContext*swc=sws_getContext(cc->width,cc->height,cc->pix_fmt,w,h,AV_PIX_FMT_BGRA,SWS_FAST_BILINEAR,0,0,0);
    AVFrame*fr=av_frame_alloc();
    AVPacket*pkt=av_packet_alloc();
    unsigned char*dst[4]={(unsigned char*)im->data,0,0,0};
    int ls[4]={im->bytes_per_line,0,0,0};
    while(av_read_frame(fc,pkt)>=0){
        if(pkt->stream_index!=si){av_packet_unref(pkt);continue;}
        avcodec_send_packet(cc,pkt);
        av_packet_unref(pkt);
        if(avcodec_receive_frame(cc,fr)==0){
            sws_scale(swc,fr->data,fr->linesize,0,fr->height,dst,ls);
            XPutImage(d,pm,gc,im,0,0,0,0,w,h);
            Atom a=XInternAtom(d,"_XROOTPMAP_ID",False),b=XInternAtom(d,"ESETROOT_PMAP_ID",False);
            XChangeProperty(d,r,a,XA_PIXMAP,32,PropModeReplace,(unsigned char*)&pm,1);
            XChangeProperty(d,r,b,XA_PIXMAP,32,PropModeReplace,(unsigned char*)&pm,1);
            XSetWindowBackgroundPixmap(d,r,pm);
            XClearWindow(d,r);
            XSetCloseDownMode(d,RetainPermanent);
            XCloseDisplay(d);
            return 0;
        }
    }
    return 1;
}
