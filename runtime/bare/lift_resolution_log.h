/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_RESOLUTION_LOG_H
#define LIFT_RESOLUTION_LOG_H
/* FIOS service owns the call sites: at most one transform and one delivery.
 * No stdout, heap or diagnostic-toggle dependency. Existing session writer. */
extern void lift_session_log_line(const char*) __attribute__((weak));
static void lift_resolution_line(const char *s) {
 static unsigned records;
 if(records>=32)return;
 ++records;
 if(records==32)s="T672 CONFIG records_capped limit=32";
 char text[512]; unsigned n=0;
 while(s[n] && s[n]!='\n' && n<sizeof(text)-1){text[n]=s[n];++n;}
 text[n]=0;
 if(lift_session_log_line)lift_session_log_line(text);
 else me1_puts(s);
}
static void lift_resolution_trace(const char *stage,const char *path,uint64_t a,uint64_t b) {
 char text[512]; unsigned n=0;
 const char *parts[]={"T672 CONFIG stage=",stage," path=",path," a=0x"};
 for(unsigned j=0;j<5;++j)for(unsigned i=0;parts[j][i]&&i<180&&n<sizeof(text)-40;++i)text[n++]=parts[j][i];
 for(int k=60;k>=0;k-=4)text[n++]="0123456789abcdef"[(a>>k)&15];
 const char *sep=" b=0x";for(unsigned i=0;sep[i];++i)text[n++]=sep[i];
 for(int k=60;k>=0;k-=4)text[n++]="0123456789abcdef"[(b>>k)&15];
 text[n]=0;lift_resolution_line(text);
}
#endif
