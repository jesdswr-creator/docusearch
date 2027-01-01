#include "../src/core/BackgroundWorkload.h"
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
using namespace DocuSearch;
static int checks=0;
static void require(bool b,const char* name){++checks;if(!b)throw std::runtime_error(name);}
int main(){
 try{
  for(int ram:{4096,8192,16384}){
   require(workloadLimits(ram,0,10,false,30,70,true,false).totalSlots==(ram<8192?1:2),"idle");
   auto a=workloadLimits(ram,0,15,true,30,70,true,false);
   require(a.totalSlots==1&&a.ocrSlots==1,"foreground");
   a=workloadLimits(ram,0,80,true,30,70,true,false);
   require(a.totalSlots==0&&a.cpuPaused,"CPU pause");
   require(workloadLimits(ram,0,65,true,30,70,true,true).cpuPaused,"hysteresis hold");
   require(!workloadLimits(ram,0,59,false,30,70,true,true).cpuPaused,"hysteresis resume");
   require(!workloadLimits(ram,0,80,true,30,70,false,true).cpuPaused,"user override");
   require(workloadLimits(ram,1,10,false,30,70,true,false).totalSlots==1,"warning");
   require(workloadLimits(ram,2,10,false,30,70,true,false).ocrSlots==0,"critical");
   require(workloadLimits(ram,3,10,false,30,70,true,false).totalSlots==0,"emergency");
  }
  BackgroundWorkload g;
  g.update(4096,0,10,true,30,70,true);
  auto ocr=g.tryEnter(WorkLane::Ocr);require(bool(ocr),"OCR first");
  require(!g.tryEnter(WorkLane::Extract),"extract waits");
  require(!g.tryEnter(WorkLane::Embed),"embed waits");
  ocr->release();ocr->release();
  require(!g.tryEnter(WorkLane::Ocr),"OCR yields to pending");
  auto e=g.tryEnter(WorkLane::Embed);require(bool(e),"embed turn");e.reset();
  require(!g.tryEnter(WorkLane::Ocr),"extract pending");
  auto x=g.tryEnter(WorkLane::Extract);require(bool(x),"extract turn");x.reset();
  require(bool(g.tryEnter(WorkLane::Ocr)),"OCR next");
  g.update(16384,0,10,false,30,70,true);
  auto d1=g.tryReserveOcrDocument(),d2=g.tryReserveOcrDocument();
  require(bool(d1)&&bool(d2),"two idle inputs");
  require(!g.tryReserveOcrDocument(),"no third input");
  g.update(16384,0,10,true,30,70,true);
  require(!g.tryReserveOcrDocument(),"foreground caps resident inputs");
  d1.reset();require(!g.tryReserveOcrDocument(),"one already resident");
  d2.reset();require(bool(g.tryReserveOcrDocument()),"residency released");
  g.update(4096,3,99,true,30,70,true);
  std::atomic<bool> cancel{false},entered{false},exited{false};
  std::thread waiter([&]{auto p=g.waitEnter(WorkLane::Embed,[&]{return cancel.load();},[]{return true;});entered=bool(p);exited=true;});
  std::this_thread::sleep_for(std::chrono::milliseconds(120));cancel=true;waiter.join();
  require(exited&&!entered,"closed gate cancelled on reset/exit");
  BackgroundWorkload lanes;lanes.update(4096,0,10,true,30,70,true);
  std::atomic<bool> stop{false},violation{false};std::atomic<int> active{0},done{0};
  std::array<std::atomic<int>,3> progress{};std::vector<std::thread> workers;
  for(int n=0;n<3;++n)workers.emplace_back([&,n]{
    for(int i=0;i<12&&!stop;++i){
      auto p=lanes.waitEnter(static_cast<WorkLane>(n),[&]{return stop.load();},[]{return true;});
      if(!p)break;
      if(++active>1)violation=true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      ++progress[n];--active;p->release();
    }
    lanes.withdraw(static_cast<WorkLane>(n));++done;
  });
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
  while(done!=3&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(20));
  stop=true;for(auto& w:workers)w.join();
  require(!violation,"one active compute slot");
  for(int n=0;n<3;++n)require(progress[n]==12,"all lanes progress");
  std::cout<<checks<<" governor assertions passed; 36 concurrent lane grants\n";return 0;
 }catch(const std::exception& ex){std::cerr<<"FAILED: "<<ex.what()<<"\n";return 1;}
}
