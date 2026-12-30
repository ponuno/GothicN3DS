// Included in gfx_soft.cpp inside g3::gfx. Share the archive decoders, mesh
// lifetime, camera math and material state, but submit geometry to GLES.
namespace gpu {
namespace {
constexpr int W=SCREEN_W*3, H=SCREEN_H*3;
GLuint program, target, color, depth, stream, array, white;
float ogMatrix[16];
std::vector<OgVertex> batch, overlay;
struct Uniforms {
    GLint matrix,mode,chunk,uv,light,fog,haze,material,bones,wind,wave,ao;
    GLint lampPos,lampRGB,lamps,shadow,shadowUV;
} u;

const char* vertex=R"(#version 300 es
precision highp float;
layout(location=0) in vec4 pos;
layout(location=1) in vec2 tex;
layout(location=2) in vec4 rgba;
uniform mat4 matrix;
uniform int mode;
uniform vec4 chunk,uv,wind,wave,shadowUV;
uniform vec3 light;
uniform vec2 fog;
uniform float ao;
uniform vec4 bones[192];
uniform vec4 lampPos[4],lampRGB[4];
uniform int lamps;
out vec2 st,maskST;
out vec4 tint;
out float visibility;
vec3 bone(int b,vec4 p){
    return vec3(dot(bones[b],p),dot(bones[b+1],p),dot(bones[b+2],p));
}
void main(){
    st=tex;
    tint=rgba;
    visibility=1.;
    maskST=vec2(0.);
    if(mode==3){
        gl_Position=vec4(pos.xy*vec2(0.005,-1./120.)+vec2(-1.,1.),0.,1.);
        return;
    }
    vec3 p=pos.xyz;
    if(mode==0){
        p*=chunk.w;
        float weight=floor(pos.w/256.);
        float x=fract(wind.z+(p.x+p.z)*wind.w)*2.-1.;
        p.xz+=wind.xy*(4.*weight*x*(1.-abs(x)));
        st=tex*uv.x+uv.yz;
        if(wave.w!=0.){
            vec3 t=fract(wave.xyz+p.x*vec3(.00057143,.00070144,.00061224)
                       +p.z*vec3(.00042857,.00086167,.00081633))*2.-1.;
            vec3 d=4.*t*(1.-abs(t))*(weight/127.);
            p.y+=dot(d,vec3(.49,.21,.21))*wave.w;
            st+=.015*(d.xy+.3*d.zz);
        }
        p+=chunk.xyz;
        maskST=(p.xz-shadowUV.xy)*shadowUV.zw;
        tint=vec4(rgba.rgb*mix(vec3(1.),light,rgba.a)*(1.-fract(pos.w/256.)*ao),1.);
        for(int i=0;i<lamps;++i){
            vec3 dist=p-lampPos[i].xyz;
            float f=max(0.,1.-dot(dist,dist)*lampPos[i].w);
            tint.rgb+=lampRGB[i].rgb*f*f*mix(1.,lampRGB[i].a,rgba.a);
        }
    }else if(mode==1){
        vec4 v=vec4(p*chunk.w,1.);
        ivec2 idx=min(ivec2(round(rgba.rg*255.)),ivec2(int(uv.w)));
        p=mix(bone(idx.x,v),bone(idx.y,v),rgba.b)+chunk.xyz;
        tint=vec4(light*rgba.a,1.);
        st=tex*uv.x;
    }
    vec4 clip=matrix*vec4(p,1.);
    if(mode==2) clip.y=-clip.y;
    visibility=clamp(fog.x-fog.y*clip.w,0.,1.);
    clip.z=clip.z*2.-clip.w;
    gl_Position=clip;
})";
const char* fragment=R"(#version 300 es
precision highp float;
in vec2 st,maskST;
in vec4 tint;
in float visibility;
uniform sampler2D imageTex,maskTex;
uniform vec3 material,haze;
uniform float shadow;
out vec4 pixel;
void main(){
    vec4 c=texture(imageTex,st)*tint;
    if(material.z<1.){
        ivec2 p=ivec2(gl_FragCoord.xy);
        int a=p.x^p.y,b=p.y;
        int rank=((a&1)<<5)|((b&1)<<4)|((a&2)<<2)|((b&2)<<1)|((a&4)>>1)|((b&4)>>2);
        if(c.a-(float(rank)*4.+2.)/255.+material.z<=1.) discard;
    }else if(c.a<=material.y) discard;
    if(shadow>0.) c.rgb*=1.-shadow*(1.-texture(maskTex,clamp(maskST,0.,1.)).r);
    pixel=vec4(mix(haze,c.rgb,visibility),c.a*material.x);
})";

bool attach(GLenum stage,const char* src){
    GLuint shader=glCreateShader(stage);
    glShaderSource(shader,1,&src,nullptr);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    if(!ok){
        char log[2048]{};
        glGetShaderInfoLog(shader,sizeof log,nullptr,log);
        std::fprintf(stderr,"shader: %s\n",log);
    }else glAttachShader(program,shader);
    glDeleteShader(shader);
    return ok;
}

void bind(Texture* t,bool clampEdges=false){
    if(!t){ glBindTexture(GL_TEXTURE_2D,white); return; }
    if(!t->gpu){
        glGenTextures(1,&t->gpu);
        t->dirty=true;
    }
    glBindTexture(GL_TEXTURE_2D,t->gpu);
    if(!t->dirty) return;
    t->dirty=false;
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,t->mipCount-1);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,t->mipCount>1 ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    if(clampEdges){
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    }
    for(int n=0;n<t->mipCount;++n)
        glTexImage2D(GL_TEXTURE_2D,n,GL_RGBA8,t->width>>n,t->height>>n,0,GL_RGBA,GL_UNSIGNED_BYTE,t->level[n]);
}

void toggle(GLenum cap,bool on){ if(on) glEnable(cap); else glDisable(cap); }
void state(int mode){
    bool ui=mode==3, world=!ui && gPass==PASS_WORLD;
    bool blend=ui || gPass==PASS_BLEND || (gPass==PASS_SKY && (gMaterialFlags&MATF_TRANSLUCENT));
    bool add=!ui && blend && (gMaterialFlags&MATF_ADD);
    toggle(GL_CULL_FACE,world && gCull && !gTwoSided);
    toggle(GL_DEPTH_TEST,!ui && gPass!=PASS_SKY);
    glDepthMask(world);
    toggle(GL_BLEND,blend);
    if(blend) glBlendFunc(GL_SRC_ALPHA,add ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
    toggle(GL_STENCIL_TEST,!ui && gOnceOn);
    if(!ui && gOnceOn){
        glStencilFunc(GL_NOTEQUAL,gOnceRef,255);
        glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
    }
    glUniform1i(u.mode,mode);
    glUniform3f(u.material,ui ? 1.f : gOpacity,!blend && (gMaterialFlags&MATF_ALPHA_TEST) ? .5f : -1.f,
                world ? gFade : 1.f);
    glUniform1f(u.shadow,0);
    if(ui) return;
    glUniformMatrix4fv(u.matrix,1,GL_FALSE,mode==2 ? ogMatrix : gViewProj.m);
    glUniform2f(u.fog,gFogA,gFogB);
    const auto* c=gFrame.fogColor;
    float k=add ? 0.f : 1.f/255.f;
    glUniform3f(u.haze,c[0]*k,c[1]*k,c[2]*k);
    bind(gTexture);
}
void streamDraw(const std::vector<OgVertex>& data){
    glBindVertexArray(array);
    glBindBuffer(GL_ARRAY_BUFFER,stream);
    glBufferData(GL_ARRAY_BUFFER,data.size()*sizeof(OgVertex),data.data(),GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES,0,data.size());
}
void quad(float x,float y,float x1,float y1,float s,float t,float s1,float t1,const u8* colorBytes){
    auto corner=[&](float a,float b,float c,float d){
        overlay.push_back({{a,b,0},c,d,colorBytes[0]/255.f,colorBytes[1]/255.f,colorBytes[2]/255.f,colorBytes[3]/255.f});
    };
    corner(x,y,s,t); corner(x1,y,s1,t); corner(x1,y1,s1,t1);
    corner(x,y,s,t); corner(x1,y1,s1,t1); corner(x,y1,s,t1);
}
}

bool init(){
    std::printf("GPU=%s %s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));
    program=glCreateProgram();
    if(!attach(GL_VERTEX_SHADER,vertex)||!attach(GL_FRAGMENT_SHADER,fragment)) return false;
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program,GL_LINK_STATUS,&ok);
    if(!ok){
        char log[2048]{};
        glGetProgramInfoLog(program,sizeof log,nullptr,log);
        std::fprintf(stderr,"link: %s\n",log);
        return false;
    }
    glUseProgram(program);
    auto loc=[](const char* n){return glGetUniformLocation(program,n);};
    u={loc("matrix"),loc("mode"),loc("chunk"),loc("uv"),loc("light"),loc("fog"),loc("haze"),
       loc("material"),loc("bones"),loc("wind"),loc("wave"),loc("ao"),loc("lampPos"),
       loc("lampRGB"),loc("lamps"),loc("shadow"),loc("shadowUV")};
    glUniform1i(loc("maskTex"),1);
    glGenVertexArrays(1,&array);
    glGenBuffers(1,&stream);
    glBindVertexArray(array);
    glBindBuffer(GL_ARRAY_BUFFER,stream);
    for(int i=0;i<3;i++) glEnableVertexAttribArray(i);
    glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(OgVertex),nullptr);
    glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,sizeof(OgVertex),(void*)offsetof(OgVertex,u));
    glVertexAttribPointer(2,4,GL_FLOAT,GL_FALSE,sizeof(OgVertex),(void*)offsetof(OgVertex,r));
    glGenFramebuffers(1,&target);
    glBindFramebuffer(GL_FRAMEBUFFER,target);
    glGenRenderbuffers(1,&color);
    glBindRenderbuffer(GL_RENDERBUFFER,color);
    glRenderbufferStorage(GL_RENDERBUFFER,GL_RGBA8,W,H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,color);
    glGenRenderbuffers(1,&depth);
    glBindRenderbuffer(GL_RENDERBUFFER,depth);
    glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,W,H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,depth);
    glGenTextures(1,&white);
    glBindTexture(GL_TEXTURE_2D,white);
    u32 solid=0xffffffff;
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,&solid);
    glDepthFunc(GL_LEQUAL);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE && !glGetError();
}
void shutdown(){
    glDeleteFramebuffers(1,&target);
    glDeleteRenderbuffers(1,&color);
    glDeleteRenderbuffers(1,&depth);
    glDeleteTextures(1,&white);
    glDeleteVertexArrays(1,&array);
    glDeleteBuffers(1,&stream);
    glDeleteProgram(program);
}
void begin(){
    glBindFramebuffer(GL_FRAMEBUFFER,target);
    glViewport(0,0,W,H);
    glDepthMask(GL_TRUE);
    const auto* c=gFrame.clearColor;
    glClearColor(c[0]/255.f,c[1]/255.f,c[2]/255.f,1);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
}
void ogBegin(const float* matrix){
    if(matrix) memcpy(ogMatrix,matrix,sizeof ogMatrix);
    gUvOffset[0]=gUvOffset[1]=0;
    gFade=gOpacity=1;
    gTexture=nullptr;
    gMaterialFlags=0;
    setPass(PASS_WORLD);
}
void triangle(const OgVertex& a,const OgVertex& b,const OgVertex& c){
    batch.push_back(a); batch.push_back(b); batch.push_back(c);
    ++gStats.trianglesSubmitted;
}
void flush(){
    if(batch.empty()) return;
    state(2);
    streamDraw(batch);
    batch.clear();
}
void mesh(Mesh* m,u32 first,u32 count,const SkinDraw* skin){
    flush();
    if(!m->vao){
        glGenVertexArrays(1,&m->vao);
        glBindVertexArray(m->vao);
        glGenBuffers(1,&m->ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,m->ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,m->indexCount*sizeof(u16),m->indices,GL_STATIC_DRAW);
        glGenBuffers(1,&m->vbo);
        glBindBuffer(GL_ARRAY_BUFFER,m->vbo);
        for(int i=0;i<3;i++) glEnableVertexAttribArray(i);
        glVertexAttribPointer(0,4,GL_SHORT,GL_FALSE,sizeof(WorldVertex),nullptr);
        glVertexAttribPointer(1,2,GL_SHORT,GL_FALSE,sizeof(WorldVertex),(void*)offsetof(WorldVertex,u));
        glVertexAttribPointer(2,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(WorldVertex),(void*)offsetof(WorldVertex,r));
        m->dirty=true;
    }else glBindVertexArray(m->vao);
    if(m->dirty){
        glBindBuffer(GL_ARRAY_BUFFER,m->vbo);
        glBufferData(GL_ARRAY_BUFFER,m->vertexCount*sizeof(WorldVertex),m->vertices,GL_STATIC_DRAW);
        m->dirty=false;
    }
    state(skin ? 1 : 0);
    if(skin){
        const auto* p=skin->origin;
        glUniform4f(u.chunk,p[0]-gAnchor[0],p[1]-gAnchor[1],p[2]-gAnchor[2],skin->posScale);
        int rows=3*min(64u,skin->boneCount);
        glUniform4fv(u.bones,rows,skin->bones);
        glUniform4f(u.uv,skin->uvScale,0,0,rows-3);
        glUniform3fv(u.light,1,skin->light);
        gStats.skinnedTriangles+=count/3;
    }else{
        glUniform4fv(u.chunk,1,gChunk);
        glUniform4f(u.uv,gUvScale,gUvOffset[0],gUvOffset[1],0);
        glUniform3fv(u.light,1,gFrame.dayLight);
        glUniform1f(u.ao,gFx.occlusion);
        if(gMaterialFlags&MATF_WIND) glUniform4f(u.wind,gFx.windX,gFx.windZ,gFx.windPhase,1.f/WIND_WAVE_CM);
        else glUniform4f(u.wind,0,0,0,0);
        glUniform4f(u.wave,gFx.waveA,gFx.waveB,gFx.waveC,(gMaterialFlags&MATF_WATER)?gFx.waveHeight:0);
        float strength=gFx.sunDark>=0 ? gFx.sunDark : gSunDark;
        if(gFx.sun && strength>0 && gPass!=PASS_SKY && !(gMaterialFlags&(MATF_ALPHA_TEST|MATF_WIND|MATF_ADD|MATF_WATER))){
            glActiveTexture(GL_TEXTURE1);
            bind(gFx.sun,true);
            glActiveTexture(GL_TEXTURE0);
            glUniform1f(u.shadow,strength);
            glUniform4f(u.shadowUV,gFx.sunX0-gAnchor[0],gFx.sunZ0-gAnchor[2],gFx.sunScaleX,gFx.sunScaleZ);
        }
        int n=gPass==PASS_WORLD ? gLamps.count : 0;
        glUniform1i(u.lamps,n);
        for(int i=0;i<n;++i){
            const auto& l=gLamps.lamp[i];
            glUniform4f(u.lampPos+i,l.pos[0]-gAnchor[0],l.pos[1]-gAnchor[1],l.pos[2]-gAnchor[2],1.f/max(1.f,l.range*l.range));
            glUniform4f(u.lampRGB+i,l.rgb[0],l.rgb[1],l.rgb[2],gLamps.dayKeep);
        }
    }
    glDrawElements(GL_TRIANGLES,count,GL_UNSIGNED_SHORT,(void*)(size_t(first)*2));
    gStats.trianglesSubmitted+=count/3;
}
void triangleUi(Texture* t,const UiTriangle& tri){
    flush();
    state(3);
    bind(t,true);
    if(tri.blend==1) glDisable(GL_BLEND);
    if(tri.blend==3) glBlendFunc(GL_SRC_ALPHA,GL_ONE);
    overlay.clear();
    const auto c=tri.rgba;
    for(const auto& v:tri.vertices)
        overlay.push_back({{v.x,v.y,0},v.u,v.v,(c>>24)/255.f,((c>>16)&255)/255.f,
                           ((c>>8)&255)/255.f,(c&255)/255.f});
    streamDraw(overlay);
}
void ui(Texture* t,const UiQuad* quads,u32 count){
    flush();
    state(3);
    bind(t,true);
    overlay.clear();
    for(u32 i=0;i<count;++i){
        const auto& q=quads[i];
        quad(q.x0,q.y0,q.x1,q.y1,float(q.u0)/t->width,float(q.v0)/t->height,
             float(q.u1)/t->width,float(q.v1)/t->height,q.rgba);
    }
    streamDraw(overlay);
}
void present(int width,int height){
    flush();
    glBindFramebuffer(GL_READ_FRAMEBUFFER,target);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    glClearColor(0,0,0,1);
    glClear(GL_COLOR_BUFFER_BIT);
    int w=min(width,height*W/H),h=min(height,width*H/W);
    int x=(width-w)/2,y=(height-h)/2;
    glBlitFramebuffer(0,0,W,H,x,y,x+w,y+h,GL_COLOR_BUFFER_BIT,GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER,target);
}
void readFrame(){
    std::vector<u8> pixels(W*H*4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,target);
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    for(int y=0;y<SCREEN_H;y++)
        for(int x=0;x<SCREEN_W;x++)
            memcpy(gColor+4*(y*SCREEN_W+x),pixels.data()+4*((H-2-y*3)*W+3*x+1),4);
}
}
