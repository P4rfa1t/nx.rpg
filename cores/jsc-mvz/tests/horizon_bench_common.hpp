#pragma once
#include <chrono>
#include <string>
#if defined(__SWITCH__)
#include <switch.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#endif
namespace nxrpg::jsc_mvz::bench {
using Clock = std::chrono::steady_clock;
inline double ms(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}
#if defined(__SWITCH__)
struct Report {
  int fd = -1;
  explicit Report(const char* prefix="jsc-bench") {
    char path[128];
    snprintf(path, sizeof(path), "sdmc:/switch/%s-%llu.log", prefix,
             (unsigned long long)armGetSystemTick());
    fd = open(path, O_EXCL | O_CREAT | O_WRONLY, 0644);
  }
  void line(std::string s) {
    s += '\n';
    if (fd < 0) return;
    for (size_t pos = 0; pos < s.size();) {
      auto n = write(fd, s.data() + pos, s.size() - pos);
      if (n <= 0) {
        close(fd);
        fd = -1;
        return;
      }
      pos += n;
    }
    if (fsync(fd) != 0) {
      close(fd);
      fd = -1;
    }
  }
  ~Report() {
    if (fd >= 0) close(fd);
  }
};
#endif
inline constexpr const char* script = R"JS(
const c=screen.getContext('2d'),sprite=new OffscreenCanvas(32,32),s=sprite.getContext('2d');
s.fillStyle='#47dfa1';s.fillRect(0,0,32,32);s.fillStyle='#214258';s.fillRect(4,4,24,24);
const actors=Array.from({length:256},(_,i)=>({x:i*73%1248,y:120+i*47%440,v:1+(i%3)}));
let frame=0;
function step(){for(let j=0;j<8;j++)for(let i=0;i<actors.length;i++){
 const a=actors[i];a.x=(a.x+a.v)%1248; a.y=120+(a.y-120+(i&1))%440;
}frame++;return actors[0].x===frame*8%1248;}
function bg(){c.fillStyle='#122637';c.fillRect(0,0,1280,720);c.fillStyle='#ffffff';c.font='32px sans-serif';}
function start(name){bg();c.fillText('JSC LLInt  /  '+name+'    +  exit',48,64);}
function dialog(){c.fillStyle='#214258';c.fillRect(32,590,1216,100);c.fillStyle='#ffffff';
 c.fillText('中文对话测试   日本語テスト   '+frame,64,650);}
function scene(){c.fillStyle='#122637';c.fillRect(0,96,1280,490);for(const a of actors)c.drawImage(sprite,a.x,a.y);dialog();}
s.getImageData(0,0,1,1).data[1]===223
)JS";
}  // namespace nxrpg::jsc_mvz::bench
