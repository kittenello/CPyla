#include "core.hpp"
int main()try{
 cv::setNumThreads(2);auto infos=load("cfg/brawlers_info.json");auto trace=load("tests/strategy.json");
 Brain brain;int passed=0;
 for(auto&f:trace){
  string filename=f["style"],name=f["brawler"];double t=f["t"];if(t==10)brain={};
  auto script=parseStyle(filename,read(fs::path("playstyles")/filename));
  Scene s;s.units={{"player",{960,540}},{"teammate",{700,540}}};s.super=s.gadget=s.hyper=true;
  if(!f["enemy"].is_null())s.units.push_back({"enemy",vec(f["enemy"])});
  auto d=brain.decide(s,t,script,name,infos.at(name),J::object());
  auto hold=f["persistent"]["time_since_holding_attack"];
  bool ok=len(d.move-vec(f["move"]))<.001&&J(d.actions)==f["actions"]&&(hold.is_null()?brain.hold<0:brain.hold==hold.get<double>());
  if(ok)passed++;else std::cerr<<filename<<" "<<name<<" "<<t<<": "<<d.json().dump()<<'\n';
 }
 std::cout<<passed<<" / "<<trace.size()<<" strategy steps\n";
 check(passed==60,"Strategy mismatch");
 check(!intercept({100,0},{800,0},300,0,500),"Unreachable");
 check(!intercept({100,0},{0,0},0,0,500),"Zero speed");
 check(intercept({100,0},{-500,0},500,0,500)->x==50,"Linear");
 for(Transform tr:vector<Transform>{{1920,1080},{1280,720},{2400,1080,240,0},{1080,1920,0,0,1},{1200,800,0,62}})check(len(tr.game(tr.screen({590,345}))-V(590,345))<1e-6,"Transform");
 Scene trap;trap.terrain=cv::Mat1b(360,640,uchar(1));check(len(route(trap,{600,300},{50,10}))==0,"Enclosed");
 trap.terrain.setTo(4);check(!trap.blocked({60,60},{90,90},true)&&trap.blocked({60,60},{90,90}),"Water");
 Controls c{fromToml("cfg/buttons_config.toml")};Decision d;d.move={0,100};d.actions={"down"};int n=0;
 auto send=[&](auto&e){check(packet(e,{1280,720}).size()==32,"Touch layout");++n;};
 c.apply(d,1);c.flush(1,send);check(c.active.size()==2,"Hold");c.release(2);c.flush(2,send);check(c.active.empty()&&n==5,"Release");
 bool refused=false;try{parseStyle("test.pyla","{\"name\":\"example\"}\nimport os");}catch(...){refused=true;}check(refused,"Unsafe script");
 check(parseStyle("test.pyla","{\"name\":\"example\"}\nmovement = (0, 100)\nattack()").commands.size()==2,"Import");
 std::cout<<"Contracts OK\n";return 0;
}catch(std::exception&e){std::cerr<<e.what();return 1;}

