#include "../src/ocr/OcrTransferPolicy.h"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
using namespace DocuSearch;
using R = OcrPngWriteResult;
static int checks=0;
static void require(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
struct Fixture {
    std::vector<bool> writes;
    std::int64_t bytes=0, fastBytes=50, legacyBytes=40;
    bool fastOk=true, legacyOk=true, resetOk=true;
    bool cancel=false, cancelInFast=false, cancelInReset=false, cancelInLegacy=false;
    int resets=0;
    R run(bool fast=true, std::int64_t limit=100) {
        return runOcrPngTransfer(fast,limit,
            [&](bool isFast){
                writes.push_back(isFast);
                bytes += isFast ? fastBytes : legacyBytes;
                if((isFast&&cancelInFast)||(!isFast&&cancelInLegacy))cancel=true;
                return isFast?fastOk:legacyOk;
            },
            [&]{++resets;if(cancelInReset)cancel=true;if(resetOk)bytes=0;return resetOk;},
            [&]{return bytes;},[&]{return cancel;});
    }
};
int main(){
    try{
        require(kOcrTransferLimit==20ll*1024*1024,"helper cap fixed");
        require(kFastOcrPngCompression==20,"Qt 6.10.3 level1 option");
        require(preferFastOcrPngDimensions(1240,1754,1240ll*1754*4),"A4 raster eligible");
        require(!preferFastOcrPngDimensions(2600,2600,2600ll*2600*4),"large RGBA legacy");
        require(!preferFastOcrPngDimensions(2000,1500,2000ll*1500*8),"16-bit input bound");
        require(preferFastOcrPngDimensions(1024,4608,kFastOcrRawBudget),"exact raw bound");
        require(!preferFastOcrPngDimensions(1024,4608,kFastOcrRawBudget+1),"padding/format bound");
        require(!preferFastOcrPngDimensions(1024,4609,1),"converted raster bound");
        require(!preferFastOcrPngDimensions(0,1,1),"zero width");
        require(!preferFastOcrPngDimensions(-1,1,1),"negative width");
        require(!preferFastOcrPngDimensions(1,-1,1),"negative height");
        require(!preferFastOcrPngDimensions(1,1,0),"empty raster");
        require(!preferFastOcrPngDimensions(std::numeric_limits<std::int64_t>::max(),
                std::numeric_limits<std::int64_t>::max(),1),"no overflow");
        { Fixture f;require(f.run()==R::Ready&&f.writes==std::vector<bool>{true}&&f.resets==0,"fast ready"); }
        { Fixture f;f.fastBytes=100;require(f.run()==R::Ready&&f.resets==0,"exact helper cap"); }
        { Fixture f;f.fastBytes=101;require(f.run()==R::Ready&&f.writes==std::vector<bool>{true,false}&&f.resets==1&&f.bytes==40,"oversize fast rewound"); }
        { Fixture f;f.fastOk=false;require(f.run()==R::Ready&&f.bytes==40&&f.resets==1,"partial failed write rewound"); }
        { Fixture f;f.fastBytes=0;require(f.run()==R::Ready&&f.resets==1,"empty fast retries"); }
        { Fixture f;f.fastBytes=101;f.legacyBytes=101;require(f.run()==R::TooLarge,"both too large"); }
        { Fixture f;f.fastOk=false;f.legacyOk=false;require(f.run()==R::Failed,"both failed"); }
        { Fixture f;f.fastOk=false;f.resetOk=false;require(f.run()==R::Failed&&f.writes.size()==1,"failed truncate no retry"); }
        { Fixture f;f.legacyBytes=101;require(f.run(false)==R::TooLarge&&f.writes==std::vector<bool>{false},"legacy cap"); }
        { Fixture f;f.legacyBytes=0;require(f.run(false)==R::Failed,"empty legacy fails"); }
        { Fixture f;f.cancel=true;require(f.run()==R::Cancelled&&f.writes.empty(),"pre-cancel no write"); }
        { Fixture f;f.cancelInFast=true;f.fastBytes=101;require(f.run()==R::Cancelled&&f.resets==0&&f.writes.size()==1,"cancel fast skips fallback"); }
        { Fixture f;f.fastBytes=101;f.cancelInReset=true;require(f.run()==R::Cancelled&&f.writes.size()==1,"cancel during reset skips legacy"); }
        { Fixture f;f.cancelInLegacy=true;require(f.run(false)==R::Cancelled,"cancel legacy no ready"); }
        { Fixture f;require(f.run(true,0)==R::Failed&&f.writes.empty(),"invalid limit"); }
        std::cout<<checks<<" OCR transfer policy assertions passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
