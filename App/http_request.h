#pragma once
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

// Feed TCP fragments one byte at a time. Each connection owns one bounded request.
struct HttpRequest {
    enum Phase { First, Headers, Body, Ready, Invalid } phase = First;
    char line[224]{}, path[96]{}, body[384]{};
    unsigned used=0, contentLength=0, headerBytes=0;
    bool post=false, longLine=false, hasLength=false;

    void put(char c) {
        if (phase==Ready || phase==Invalid) return;
        if (!c) { phase=Invalid; return; }
        if (phase==Body) {
            body[used++]=c;
            if (used==contentLength) { body[used]=0; phase=Ready; }
            return;
        }
        if (++headerBytes>8192) { phase=Invalid; return; }
        if (c!='\n') {
            if (c!='\r') {
                if (used+1<sizeof(line)) line[used++]=c;
                else longLine=true;
            }
            return;
        }
        line[used]=0;
        if (phase==First) {
            char *uri=strchr(line,' ');
            char *version=uri ? strchr(uri+1,' ') : nullptr;
            if (!version || longLine) { phase=Invalid; return; }
            *uri++=0; *version++=0;
            if (char *query=strchr(uri,'?')) *query=0;
            post=!strcmp(line,"POST");
            if ((!post && strcmp(line,"GET")) || *uri!='/' || strlen(uri)>=sizeof(path) ||
                strncmp(version,"HTTP/1.",7)) { phase=Invalid; return; }
            strcpy(path,uri);
            phase=Headers;
        } else if (!used) {
            phase=contentLength ? Body : Ready;
        } else if (!strncasecmp(line,"Content-Length:",15)) {
            char *p=line+15;
            while (*p==' ' || *p=='\t') ++p;
            char *end;
            unsigned long length=strtoul(p,&end,10);
            if (longLine || *p<'0' || *p>'9' || *end || hasLength || length>=sizeof(body)) phase=Invalid;
            else { contentLength=length; hasLength=true; }
        } else if (!strncasecmp(line,"Transfer-Encoding:",18)) phase=Invalid;
        used=0; longLine=false;
    }
};

inline int hexDigit(char c) {
    if (c>='0' && c<='9') return c-'0';
    if (c>='a' && c<='f') return c-'a'+10;
    if (c>='A' && c<='F') return c-'A'+10;
    return -1;
}

inline bool formField(const char *form,const char *key,char *out,size_t size) {
    size_t k=strlen(key);
    while (*form) {
        const char *end=strchr(form,'&');
        if (!end) end=form+strlen(form);
        if (size_t(end-form)>k && !memcmp(form,key,k) && form[k]=='=') {
            size_t n=0;
            for (const char *p=form+k+1;p!=end;++p) {
                unsigned char c=*p;
                if (c=='%') {
                    if (end-p<3 || hexDigit(p[1])<0 || hexDigit(p[2])<0) return false;
                    c=16*hexDigit(p[1])+hexDigit(p[2]); p+=2;
                } else if (c=='+') c=' ';
                if (c<32 || c==127 || n+1>=size) return false;
                out[n++]=c;
            }
            out[n]=0; return true;
        }
        form=*end ? end+1 : end;
    }
    return false;
}
