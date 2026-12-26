// Fallback for Unity's linked GLES programs, independent of shader source and caches.
// Included in RenderHooks.cpp inside its anonymous namespace.
// The effect's own program is the same for every game shader with its inputs in the same places: made once for each layout.
struct ParticlePass {
    GLint pos, color, uv;
    GLuint pass;  // 0: it did not build
    GLint modelOut, vpOut, stOut, tintOut, texOut, fxOut, fogOut, lookOut, rampOut;
};
thread_local std::vector<ParticlePass> tParticlePasses;
struct LinkedParticle {
    GLuint program=0, pass=0;
    GLint pos=-1, color=-1, uv=-1, tex=-1, transform=-1, tint=-1;
    GLint model[4]{}, vp[4]{};
    GLint modelOut=-1,vpOut=-1,stOut=-1,tintOut=-1,texOut=-1,fxOut=-1;
    bool failed=false;
    // How the game's shader makes its colour. The blend mode picks between the last three at each draw.
    enum Look { kNormal = 0, kSoft = 1, kPremultiplied = 2, kAddMultiply = 3, kLightning = 4 };
    bool lightning=false;
    GLint boltColor=-1, bright=-1, fade=-1;
    GLfloat boltIn[4]={1,1,1,1}, brightIn=1, fadeIn=1;
    GLint lookOut=-1, rampOut=-1;
    // Why an effect shader is left alone: 1 depth texture (soft particles), 2 other inputs, 3 other layout, 4 other names.
    signed char skip=0;
    // Copies of what Unity uploaded. Asking the driver for them costs a round trip per value on an emulator.
    GLfloat m[16]{}, v[16]{}, stIn[4]{}, tintIn[4]={1,1,1,1};
    GLint sampler=-1, fogOut=-1;
    unsigned known=0;  // bits 0..3 model, 4..7 view-projection, 8 texture transform, 9 tint, 10..12 lightning
    unsigned wanted() const {
        return 0x1ffu | (tint>=0 ? 0x200u : 0u) | (boltColor>=0 ? 0x400u : 0u) | (bright>=0 ? 0x800u : 0u) | (fade>=0 ? 0x1000u : 0u);
    }
    void noteFloat(GLint loc, GLfloat value) {
        if(loc==bright) { brightIn=value; known|=0x800; }
        else if(loc==fade) { fadeIn=value; known|=0x1000; }
    }
    bool sameInputs(const LinkedParticle &o) const {
        return !memcmp(m,o.m,sizeof m) && !memcmp(v,o.v,sizeof v) && !memcmp(stIn,o.stIn,sizeof stIn) &&
               !memcmp(tintIn,o.tintIn,sizeof tintIn) && !memcmp(boltIn,o.boltIn,sizeof boltIn) &&
               brightIn==o.brightIn && fadeIn==o.fadeIn;
    }
    // True when the shader has no setting besides the plain ones (and lightning's): then its colour is
    // texture x vertex colour and nothing unknown is going on.
    static bool onlyPlainUniforms(GLuint p, bool bolt) {
        GLint n=0;
        glGetProgramiv(p,GL_ACTIVE_UNIFORMS,&n);
        for(int i=0;i<n;++i) {
            char key[96]{}; GLint size=0; GLenum ty=0;
            glGetActiveUniform(p,i,sizeof key,nullptr,&size,&ty,key);
            if(!strncmp(key,"hlslcc_mtx4x4unity_ObjectToWorld",32) || !strncmp(key,"hlslcc_mtx4x4unity_MatrixVP",27) ||
               !strncmp(key,"unity_Fog",9) || !strcmp(key,"_MainTex") || !strcmp(key,"_MainTex_ST")) continue;
            if(bolt && (!strcmp(key,"_LightningColor") || !strcmp(key,"_Brightness") || !strcmp(key,"_Fade"))) continue;
            return false;
        }
        return true;
    }
    void note(GLint loc, GLsizei n, const GLfloat *value) {
        if(loc==transform) { memcpy(stIn,value,sizeof stIn); known|=0x100; return; }
        if(loc==tint) { memcpy(tintIn,value,sizeof tintIn); known|=0x200; return; }
        if(loc==boltColor) { memcpy(boltIn,value,sizeof boltIn); known|=0x400; return; }
        for(int i=0;i<4;++i) {
            const int left=n<4-i ? n : 4-i;
            if(loc==model[i]) {
                memcpy(m+4*i,value,size_t(left)*16);
                for(int k=i;k<i+left;++k) known|=1u<<k;
                return;
            }
            if(loc==vp[i]) {
                memcpy(v+4*i,value,size_t(left)*16);
                for(int k=i;k<i+left;++k) known|=16u<<k;
                return;
            }
        }
    }
    void query() {
        for(int i=0;i<4;++i) {
            glGetUniformfv(program,model[i],m+4*i);
            glGetUniformfv(program,vp[i],v+4*i);
        }
        glGetUniformfv(program,transform,stIn);
        if(tint>=0) glGetUniformfv(program,tint,tintIn);
        if(boltColor>=0) glGetUniformfv(program,boltColor,boltIn);
        if(bright>=0) glGetUniformfv(program,bright,&brightIn);
        if(fade>=0) glGetUniformfv(program,fade,&fadeIn);
        known=wanted();
    }
    void inspect(GLuint p) {
        ++config().linkedPrograms;
        if(glGetUniformLocation(p,"_ClipRect")>=0) return;
        color=glGetAttribLocation(p,"in_COLOR0");
        if(glGetUniformLocation(p,"_MainTex")<0) { if(color>=0) skip=4; return; }
        pos=glGetAttribLocation(p,"in_POSITION0");
        uv=glGetAttribLocation(p,"in_TEXCOORD0");
        if(color<0 || pos<0 || uv<0) return;
        tint=glGetUniformLocation(p,"_TintColor");
        GLint count=0;
        glGetProgramiv(p,GL_ACTIVE_ATTRIBUTES,&count);
        if(count!=3) { skip=3; return; }
        ++config().linkedLayouts;
        GLenum pt=0,ut=0,ct=0;
        for(int i=0;i<3;++i) {
            char key[96]{}; GLint size=0; GLenum ty=0;
            glGetActiveAttrib(p,i,sizeof key,nullptr,&size,&ty,key);
            if(!strcmp(key,"in_POSITION0")) pt=ty;
            if(!strcmp(key,"in_TEXCOORD0")) ut=ty;
            if(!strcmp(key,"in_COLOR0")) ct=ty;
        }
        skip=2;  // cleared at the end when everything fits
        if(ct!=GL_FLOAT_VEC4) return;
        if(glGetUniformLocation(p,"_CameraDepthTexture")>=0) { skip=1; return; }
        if(pt==GL_FLOAT_VEC4 && ut==GL_FLOAT_VEC2 && tint<0) {
            boltColor=glGetUniformLocation(p,"_LightningColor");
            bright=glGetUniformLocation(p,"_Brightness");
            fade=glGetUniformLocation(p,"_Fade");
            lightning=boltColor>=0 && bright>=0;
            if(!onlyPlainUniforms(p,lightning)) return;
        } else if(!((pt==GL_FLOAT_VEC4 && ut==GL_FLOAT_VEC2) ||
             (pt==GL_FLOAT_VEC3 && ut==GL_FLOAT_VEC3 && tint<0))) return;
        tex=glGetUniformLocation(p,"_MainTex");
        transform=glGetUniformLocation(p,"_MainTex_ST");
        if(transform<0) return;
        const char *names[]={"hlslcc_mtx4x4unity_ObjectToWorld[0]","hlslcc_mtx4x4unity_MatrixVP[0]","_MainTex"};
        GLuint idx[3]; GLint types[3],lengths[3];
        glGetUniformIndices(p,3,names,idx);
        for(auto i:idx) if(i==GL_INVALID_INDEX) return;
        glGetActiveUniformsiv(p,3,idx,GL_UNIFORM_TYPE,types);
        glGetActiveUniformsiv(p,3,idx,GL_UNIFORM_SIZE,lengths);
        if(types[0]!=GL_FLOAT_VEC4 || types[1]!=GL_FLOAT_VEC4 || types[2]!=GL_SAMPLER_2D ||
           lengths[0]!=4 || lengths[1]!=4) return;
        for(int i=0;i<4;++i) {
            char key[80];
            snprintf(key,sizeof key,"hlslcc_mtx4x4unity_ObjectToWorld[%d]",i);
            model[i]=glGetUniformLocation(p,key);
            snprintf(key,sizeof key,"hlslcc_mtx4x4unity_MatrixVP[%d]",i);
            vp[i]=glGetUniformLocation(p,key);
            if(model[i]<0 || vp[i]<0) return;
        }
        program=p;
        skip=0;
        ++config().linkedParticles;
    }
    bool take(const ParticlePass &o) {
        pass=o.pass; failed=!o.pass;
        modelOut=o.modelOut; vpOut=o.vpOut; stOut=o.stOut; tintOut=o.tintOut; texOut=o.texOut;
        fxOut=o.fxOut; fogOut=o.fogOut; lookOut=o.lookOut; rampOut=o.rampOut;
        return pass!=0;
    }
    bool build() {
        for(const ParticlePass &o : tParticlePasses) if(o.pos==pos && o.color==color && o.uv==uv) return take(o);
        static const char *vertex=R"GL(#version 300 es
in vec4 vertex;
in vec4 pigment;
in vec3 coords;
uniform mat4 model, vp;
uniform vec4 st, tint;
uniform vec2 fog;
uniform float ramp;  // lightning fades out along its length
out mediump vec4 shade;
out highp vec2 uv;
void main() {
    gl_Position=vp*(model*vec4(vertex.xyz,1.0));
    uv=coords.xy*st.xy+st.zw;
    shade=pigment*tint*mix(1.0,1.0-coords.x,ramp);
    // The added light fades with the zone's fog, or far effects would shine through the haze.
    shade.rgb*=clamp(gl_Position.w*fog.x+fog.y,0.0,1.0);
}
)GL";
        static const char *fragment=R"GL(#version 300 es
precision highp float;
uniform sampler2D sprite;
uniform vec3 settings;
uniform float look;  // LinkedParticle::Look
in mediump vec4 shade;
in highp vec2 uv;
out vec4 lightOut;
void main() {
    vec4 src=texture(sprite,uv);
    if(look>3.5) src=min(src*src*shade,vec4(1.));
    else src*=shade;
    float a=look>2.5 && look<3.5 ? 1. : clamp(src.a,0.,1.);
    float b=max(src.r,max(src.g,src.b));
    if(settings.z<0.) {
        lightOut=vec4(1.,0.01,0.66,clamp(4.*a*smoothstep(0.,0.18,b),0.,1.));
        return;
    }
    float spin=0.;
    if(settings.z>0.) {
        float arc=sin(dot(uv,vec2(16.,-9.))+settings.y);
        spin=sin(dot(uv,vec2(9.,18.))-settings.y+1.7*arc);
        spin*=1.-smoothstep(0.025,0.12,max(fwidth(uv.x),fwidth(uv.y)));
    }
    float center=smoothstep(.18,.94,a*b);
    vec3 hue=max(vec3(0.),src.rgb-.28*(b-src.rgb));
    vec3 light=mix(hue,vec3(b),.34*center);
    float energy=(1.15-.73*center+.38*spin)*settings.x;
    // Soft and premultiplied sprites are added without the blend unit's alpha, as the game does.
    float weight=look>0.5 && look<1.5 ? a : look>1.5 && look<2.5 ? clamp(shade.a,0.,1.) : 1.;
    lightOut=vec4(light*energy*weight,a);
}
)GL";
        GLuint v=glCreateShader(GL_VERTEX_SHADER),f=glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(v,1,&vertex,nullptr);glCompileShader(v);
        glShaderSource(f,1,&fragment,nullptr);glCompileShader(f);
        pass=glCreateProgram();glAttachShader(pass,v);glAttachShader(pass,f);
        glBindAttribLocation(pass,pos,"vertex");glBindAttribLocation(pass,color,"pigment");
        glBindAttribLocation(pass,uv,"coords");
        glLinkProgram(pass);glDeleteShader(v);glDeleteShader(f);
        GLint ok=0;glGetProgramiv(pass,GL_LINK_STATUS,&ok);
        if(!ok) {
            glDeleteProgram(pass);pass=0;failed=true;++config().particleRejects;
            tParticlePasses.push_back({pos,color,uv,0,-1,-1,-1,-1,-1,-1,-1,-1,-1});
            return false;
        }
        modelOut=glGetUniformLocation(pass,"model");vpOut=glGetUniformLocation(pass,"vp");
        stOut=glGetUniformLocation(pass,"st");tintOut=glGetUniformLocation(pass,"tint");
        texOut=glGetUniformLocation(pass,"sprite");fxOut=glGetUniformLocation(pass,"settings");
        fogOut=glGetUniformLocation(pass,"fog");
        lookOut=glGetUniformLocation(pass,"look");rampOut=glGetUniformLocation(pass,"ramp");
        tParticlePasses.push_back({pos,color,uv,pass,modelOut,vpOut,stOut,tintOut,texOut,fxOut,fogOut,lookOut,rampOut});
        return true;
    }
};
thread_local GLuint linkedCurrent=0;
