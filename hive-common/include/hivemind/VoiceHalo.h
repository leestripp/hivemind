// ============================================================================
// Voice halo. Shared by GtkGLArea (GL 3.3) and GLSurfaceView (ES 2.0).
// The platform supplies the GL headers, current context and frame clock.
// ============================================================================
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace hive::voice {

/// Four independent envelopes. Idle is the unoccupied weight. This allows
/// e.g. Speaking -> Idle without passing through Thinking and Listening.
struct Motion {
    std::array<float,4> weights{};
    std::array<float,48> history{};
    float level = 0, time = 0, phase = 0, fraction = 0;

    void advance(float dt, float target, int state) {
        dt = std::clamp(dt, 0.f, .1f);
        if (!std::isfinite(target) || (state != 1 && state != 3)) target = 0;
        // Preserve syllable gaps. A square root raised the noise floor
        // and a long release blurred consecutive words into one pulse.
        target = std::clamp(target, 0.f, 1.f);
        target *= 1.7f - .7f * target;
        float fade = 1.f - std::exp(-dt * 6.5f);
        for (int i = 0; i < 4; ++i)
            weights[i] += ((state == i + 1 ? 1.f : 0.f) - weights[i]) * fade;
        level += (target - level) * (1.f - std::exp(-dt * (target > level ? 46.f : 15.f)));
        // Time-continuous drift, even after a long idle or a state change.
        time += dt;
        phase += dt * (.34f + .26f*weights[0] + .68f*weights[1] + .4f*weights[2]
                       + .95f*weights[3] + .44f*level);
        fraction += dt * 32.f;
        while (fraction >= 1.f) {
            std::move_backward(history.begin(), history.end()-1, history.end());
            history[0] = level;
            fraction -= 1.f;
        }
    }
};

namespace shader {
#ifdef HIVE_VOICE_ES
constexpr const char* vertex = "#version 100\nprecision highp float;\n#define IN attribute\n#define OUT varying mediump\n";
constexpr const char* fragment = "#version 100\nprecision mediump float;\n#define IN varying mediump\n#define colorOut gl_FragColor\n";
#else
constexpr const char* vertex = "#version 330 core\n#define IN in\n#define OUT out\n";
constexpr const char* fragment = "#version 330 core\n#define IN in\nout vec4 colorOut;\n";
#endif

// Coordinates are in units of half the shorter side. All passes share the
// same framing. The field fades towards the edges.
constexpr const char* fieldVertex = R"(
IN vec4 seed;
OUT vec2 uv;
void main(){
    uv=seed.xy;
    gl_Position=vec4(uv,0.,1.);
})";
constexpr const char* fieldFragment = R"(
IN vec2 uv;
uniform vec4 dims;
uniform vec3 tint;
void main(){
    vec2 p=uv/dims.xy;
    float r=length(p);
    // Skip the hexagon distance calculation in the empty portrait margins.
    if (r >= 1.05) {
        colorOut=vec4(.018,.03,.055,1.);
        return;
    }
    float halo=max(0., 1.-abs(r-.53)*2.0);
    float edge=1.-smoothstep(.62,1.05,r);
    vec2 q=p*14.;
    vec2 tile=vec2(1.,1.73205);
    vec2 a=mod(q,tile)-.5*tile, b=mod(q+.5*tile,tile)-.5*tile;
    vec2 h=abs(dot(a,a)<dot(b,b) ? a:b);
    float d=max(h.x,dot(h,vec2(.5,.866025)));
    float cells=smoothstep(.455,.5,d)*(.5+.5*halo);
    vec3 glow=tint*(.016+.115*halo*halo+.05*cells);
    colorOut=vec4(vec3(.018,.03,.055)+glow*edge,1.);
})";

constexpr const char* swarmVertex = R"(
IN vec4 seed;
OUT vec4 ink;
OUT float side;
uniform vec4 dims; // clip scale xy, half-side pixels, sub-sample offset
uniform vec4 mode; // listen, think, speak, process
uniform vec3 tint, accent;
uniform vec3 clockData; // elapsed time, integrated angular phase, level
uniform float audio[48];
const float TAU=6.2831853;
float sq(float x){return x*x;}
void main(){
    float t=clockData.x, p=clockData.y, vol=clockData.z;
    float listen=mode.x, think=mode.y, speak=mode.z, process=mode.w;
    float pulse=.5+.5*sin(2.5*t);
    float idle=1.-dot(mode,vec4(1.));
    float reactivity=listen+speak;
    float amp=vol*reactivity;
    float scale=.95+.023*sin(t*1.38)+.09*listen+.12*speak-.1*process;
    float theta=seed.x*TAU;
    float band=seed.y;
    float s=seed.z;
    bool dust=seed.w<0.;
    bool inner=seed.w==2.;
    bool bloom=seed.w==1.;
    side=dust ? 0. : s;
    if(dust) theta+=p*(.19+.41*s)+.08*sin(1.7*t+band*19.);
    float lobe=sin(3.*theta-1.62*p);
    float fold=sin(5.*theta+1.1*p);
    float sweep=pow(.5+.5*cos(3.*theta-3.6*p),6.);
    float shape=sin(6.*theta+.5*p);
    float z=sin(2.*theta+band*3.8+p);
    float radius=.56+.039*lobe+.024*fold+.015*shape;
    radius+=.063*sin(2.*theta+band*2.35-p)+.067*band*cos(3.*theta+1.29*p);
    radius+=.023*sin(4.*theta+band*2.9+1.9*p);
    radius+=think*(.083*sweep+.035*shape)+process*(.065*shape+.042*pulse);
    // Make the whole silhouette kick out with the current vowel.
    radius+=amp*(.115+.055*sin(7.*theta-3.*p+band)+.036*sin(11.*theta+2.2*p));
    float tone=.5+.5*cos(2.*theta+p+band*1.4);
    vec3 col=mix(tint,accent,tone*.87);
    float depth=.62+.38*z;
    float intensity=(.32+.48*depth+.55*amp+.68*sweep*think);
    float width=0.;
    if(dust){
        // A stable cloud with a few brighter, fast pollen grains. The
        // direction of flight distinguishes intake from playback.
        float id=-seed.w;
        float flight=fract(id+p*(.16+s*.18));
        float trail=mix(.12*band, .44*band, s);
        float age=1.-abs(2.*flight-1.);
        radius+=trail + (speak-listen)*(.22*(flight-.5)) + .028*sin(t*2.+id*47.);
        radius+=amp*(.11*band+.065*sin(113.*id+theta));
        float fade=smoothstep(.19,.39,radius);
        float sparkle=.6+.4*sin(t*(1.7+2.*s)+id*97.);
        float gold=step(.915,id);
        col=mix(col,vec3(1.,.61,.16),gold);
        intensity=(.4+sparkle*.85+amp*.55+think*sweep)*smoothstep(0.,.4,age)*fade;
        gl_PointSize=clamp((.007+.017*sq(s)+.011*gold)*dims.z*(.8+.43*sparkle+.32*amp),2.,28.);
    }else if(inner){
        // Actual recent speech: two mirrored paths, drawn from the newest
        // sample at the top towards the oldest at the bottom.
        float age=abs(fract(seed.x+.25)-.5)*2.;
        float index=clamp(age*45.+1.-dims.w,0.,46.99);
        int i=int(index);
        float sampleLevel=mix(audio[i],audio[i+1],fract(index))*(1.-smoothstep(.76,1.,age));
        // The white stroke expands immediately. The ripples carry the
        // shape of the last syllables around the ring after each attack.
        float wave=sampleLevel*(.067+.055*sin(24.*theta+2.*band)+.023*cos(44.*theta));
        radius=.353+.013*sin(3.*theta+2.*p)+.009*sin(6.*theta-1.6*p);
        radius+=amp*(.102+.028*sin(8.*theta-1.7*p));
        radius+=band*(.009+.019*amp)+wave*reactivity*(1.+.5*band);
        radius+=.033*process*shape+think*(.043*sweep+.012*shape);
        col=mix(tint,vec3(.91,.99,1.),.78-.52*abs(band));
        intensity=(1.-.63*abs(band))*(.78+.21*pulse+.47*amp+.38*sweep);
        width=max(.0048,1.76/dims.z)*(1.+.54*amp);
        if(abs(band)<.1) intensity*=1.85;
        if(band>1.5){
            radius-=band*(.009+.019*amp+.5*wave*reactivity);
            col=tint;
            intensity=.31+.22*amp;
            width=.055;
        }
    }else{
        width=bloom ? .072 : max(.0028,1.14/dims.z);
        intensity*=bloom ? .16 : .47;
    }
    if(!dust) radius+=side*width;
    vec2 xy=vec2(cos(theta),sin(theta))*radius*scale;
    // Subtle perspective on the woven outer surface.
    if(!inner) xy*=1.+.06*z;
    gl_Position=vec4(xy*dims.xy,0.,1.);
    ink=vec4(col,intensity*(1.-smoothstep(.83,1.,length(xy)))*(1.-.08*idle));
})";

constexpr const char* ribbonFragment = R"(
IN vec4 ink;
IN float side;
void main(){
    float f=max(0.,1.-abs(side));
    colorOut=vec4(ink.rgb*(ink.a*f*f),0.);
})";
constexpr const char* particleFragment = R"(
IN vec4 ink;
void main(){
    vec2 d=gl_PointCoord*2.-1.;
    float r=dot(d,d);
    float a=max(0.,1.-r);
    float k=max(0.,1.-r*5.);
    colorOut=vec4(ink.rgb*ink.a*(.26*a*a+1.17*k*k),0.);
})";
} // namespace shader

class Halo {
    struct Program {
        GLuint id = 0;
        GLint dims=-1, mode=-1, tint=-1, accent=-1, clock=-1, audio=-1;
    };
    Program field_, ribbons_, particles_;
    GLuint buffer_ = 0;
    GLsizei strips_ = 0, points_ = 0;
    Motion motion_;
    static GLuint compile(GLenum type, const char* source, std::string& error) {
        GLuint id=glCreateShader(type);
        const char* parts[]={type==GL_VERTEX_SHADER ? shader::vertex : shader::fragment,source};
        glShaderSource(id,2,parts,nullptr);
        glCompileShader(id);
        GLint ok=0;
        glGetShaderiv(id,GL_COMPILE_STATUS,&ok);
        if(ok) return id;
        char log[2048]={};
        glGetShaderInfoLog(id,sizeof(log),nullptr,log);
        error=log;
        glDeleteShader(id);
        return 0;
    }
    static bool link(Program& out, const char* vertex, const char* fragment, std::string& error) {
        GLuint vs=compile(GL_VERTEX_SHADER,vertex,error);
        if(!vs) return false;
        GLuint fs=compile(GL_FRAGMENT_SHADER,fragment,error);
        if(!fs){ glDeleteShader(vs); return false; }
        out.id=glCreateProgram();
        glAttachShader(out.id,vs);
        glAttachShader(out.id,fs);
        glBindAttribLocation(out.id,0,"seed");
        glLinkProgram(out.id);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok=0;
        glGetProgramiv(out.id,GL_LINK_STATUS,&ok);
        if(!ok){
            char log[2048]={};
            glGetProgramInfoLog(out.id,sizeof(log),nullptr,log);
            error=log;
            return false;
        }
        out.dims=glGetUniformLocation(out.id,"dims");
        out.mode=glGetUniformLocation(out.id,"mode");
        out.tint=glGetUniformLocation(out.id,"tint");
        out.accent=glGetUniformLocation(out.id,"accent");
        out.clock=glGetUniformLocation(out.id,"clockData");
        out.audio=glGetUniformLocation(out.id,"audio[0]");
        return true;
    }
public:
    bool init(std::string& error) {
        if(!link(field_,shader::fieldVertex,shader::fieldFragment,error) ||
           !link(ribbons_,shader::swarmVertex,shader::ribbonFragment,error) ||
           !link(particles_,shader::swarmVertex,shader::particleFragment,error)){
            destroy();
            return false;
        }
        using Vertex=std::array<float,4>;
        std::vector<Vertex> vertices{{-1,-1,0,0},{1,-1,0,0},{-1,1,0,0},{1,1,0,0}};
        constexpr int steps=256;
        auto band=[&](float position,float kind){
            // Degenerate triangles join all bands in a single strip.
            if(vertices.size()>4){
                vertices.push_back(vertices.back());
                vertices.push_back({0,position,-1,kind});
            }
            for(int i=0;i<=steps;++i)
                for(float edge : {-1.f,1.f})
                    vertices.push_back({float(i)/steps,position,edge,kind});
        };
        for(int i=-10;i<=10;++i) band(.1f*i,0);
        for(int i=-2;i<=2;++i) band(.5f*i,1);
        for(int i=-2;i<=2;++i) band(.5f*i,2);
        band(2,2);
        strips_=GLsizei(vertices.size()-4);
        uint32_t random=0x9e3779b9u;
        auto sample=[&]{
            random^=random<<13;
            random^=random>>17;
            random^=random<<5;
            return float(random>>8)/16777216.f;
        };
        points_=2400;
        for(int i=0;i<points_;++i)
            vertices.push_back({sample(),sample()*2-1,sample(),-.001f-.999f*sample()});
        glGenBuffers(1,&buffer_);
        glBindBuffer(GL_ARRAY_BUFFER,buffer_);
        glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(vertices.size()*sizeof(Vertex)),vertices.data(),GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER,0);
        return true;
    }
    void destroy(){
        if(buffer_) glDeleteBuffers(1,&buffer_);
        for(auto id : {field_.id,ribbons_.id,particles_.id}) if(id) glDeleteProgram(id);
        *this=Halo{};
    }
    GLuint fieldId() const { return field_.id; }
    GLuint swarmId() const { return particles_.id; }
    float level() const { return motion_.level; }

    void draw(int w,int h,float dt,float level,int state) {
        if(!buffer_ || w<1 || h<1) return;
        motion_.advance(dt,level,state);
        auto& m=motion_;
        float size=std::min(w,h);
        // Azure at rest, ice while listening, honey while thinking, mint
        // during playback and violet during transcription.
        float palette[6]={.10f,.72f,1.f,.35f,.21f,1.f};
        constexpr float colors[][6]={{.18f,1.f,.96f,.12f,.43f,1.f},
                                     {1.f,.69f,.14f,1.f,.17f,.055f},
                                     {.06f,1.f,.64f,.12f,.72f,1.f},
                                     {.69f,.36f,1.f,.96f,.2f,.62f}};
        for(int j=0;j<6;++j) {
            float base=palette[j];
            for(int i=0;i<4;++i) palette[j]+=m.weights[i]*(colors[i][j]-base);
        }
        auto use=[&](const Program& program){
            glUseProgram(program.id);
            glUniform4f(program.dims,size/w,size/h,size*.5f,m.fraction);
            glUniform4fv(program.mode,1,m.weights.data());
            glUniform3fv(program.tint,1,palette);
            glUniform3fv(program.accent,1,palette+3);
            glUniform3f(program.clock,m.time,m.phase,m.level);
            glUniform1fv(program.audio,48,m.history.data());
        };
        glViewport(0,0,w,h);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glBindBuffer(GL_ARRAY_BUFFER,buffer_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,4*sizeof(float),nullptr);
        use(field_);
        glDrawArrays(GL_TRIANGLE_STRIP,0,4);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE,GL_ONE);
        use(ribbons_);
        glDrawArrays(GL_TRIANGLE_STRIP,4,strips_);
        use(particles_);
        glDrawArrays(GL_POINTS,4+strips_,points_);
        glDisableVertexAttribArray(0);
        glBindBuffer(GL_ARRAY_BUFFER,0);
        glDisable(GL_BLEND);
        glUseProgram(0);
    }
};
} // namespace hive::voice
