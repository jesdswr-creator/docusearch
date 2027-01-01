#include "../src/database/SqliteAtomicCopy.h"
#include <chrono>
#include <cstdio>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
using Db=std::unique_ptr<sqlite3,decltype(&sqlite3_close)>;
static int checks=0;
static void require(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
static Db openDb(const std::string& path){
 sqlite3* db=nullptr;require(sqlite3_open(path.c_str(),&db)==SQLITE_OK,"open");return Db(db,sqlite3_close);
}
static void sql(sqlite3* db,const char* statement){require(sqlite3_exec(db,statement,nullptr,nullptr,nullptr)==SQLITE_OK,statement);}
static int value(sqlite3* db){
 sqlite3_stmt* s=nullptr;require(sqlite3_prepare_v2(db,"SELECT v FROM Fixture;",-1,&s,nullptr)==SQLITE_OK,"query");
 require(sqlite3_step(s)==SQLITE_ROW,"row");int v=sqlite3_column_int(s,0);sqlite3_finalize(s);return v;
}
int main(){
 const std::string base="atomic-snapshot-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
 const std::string srcPath=base+"-source.db",dstPath=base+"-dest.db";
 struct Cleanup{std::string a,b;~Cleanup(){for(auto p:{a,b})for(auto s:{"","-wal","-shm"})std::remove((p+s).c_str());}} cleanup{srcPath,dstPath};
 try{
  auto src=openDb(srcPath),dest=openDb(dstPath),reader=openDb(dstPath);
  sql(src.get(),"CREATE TABLE Fixture(v INTEGER); INSERT INTO Fixture VALUES(42);");
  sql(dest.get(),"PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0; CREATE TABLE Fixture(v INTEGER); INSERT INTO Fixture VALUES(17);");
  sqlite3_busy_timeout(dest.get(),10);
  sql(reader.get(),"BEGIN");require(value(reader.get())==17,"old reader snapshot");
  std::string error;
  require(DocuSearch::copySqliteSnapshot(dest.get(),src.get(),1000,error),"WAL restore with active reader");
  require(value(dest.get())==42,"dest new snapshot");
  require(value(reader.get())==17,"external reader old coherent snapshot");
  sql(reader.get(),"COMMIT");require(value(reader.get())==42,"reader sees restored snapshot");
  sql(dest.get(),"UPDATE Fixture SET v=91;");
  sql(reader.get(),"BEGIN IMMEDIATE");
  require(!DocuSearch::copySqliteSnapshot(dest.get(),src.get(),50,error)&&!error.empty(),"writer conflict rejected");
  require(value(dest.get())==91,"old destination preserved on writer conflict");
  sql(reader.get(),"ROLLBACK");
  require(DocuSearch::copySqliteSnapshot(dest.get(),src.get(),1000,error),"retry committed");
  require(value(dest.get())==42,"retry contents");
  reader.reset();
  sql(dest.get(),"PRAGMA journal_mode=DELETE; UPDATE Fixture SET v=11;");
  reader=openDb(dstPath);sql(reader.get(),"BEGIN");require(value(reader.get())==11,"rollback reader");
  require(!DocuSearch::copySqliteSnapshot(dest.get(),src.get(),50,error),"rollback journal active reader blocks restore");
  sql(reader.get(),"COMMIT");
  require(value(dest.get())==11,"failed commit preserved old");
  require(DocuSearch::copySqliteSnapshot(dest.get(),src.get(),1000,error),"restore after read lock gone");
  require(value(dest.get())==42,"snapshot exact");
  require(!DocuSearch::copySqliteSnapshot(dest.get(),dest.get(),1000,error),"same connection invalid");
  sql(dest.get(),"BEGIN");require(!DocuSearch::copySqliteSnapshot(dest.get(),src.get(),1000,error),"dest transaction rejected");sql(dest.get(),"ROLLBACK");
  std::cout<<checks<<" atomic SQLite restore assertions passed\n";return 0;
 }catch(const std::exception&e){std::cerr<<"FAILED "<<e.what()<<"\n";return 1;}
}
