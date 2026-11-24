// gm bindings for the skin engine (ported from FsmlScript.cpp of Furnarchy 2).
#include "fsml_script.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <vector>

#include "../win_util.hpp"
#include "gm/gmCall.h"
#include "gm/gmMachine.h"
#include "skin_ini.h"

using std::string;

namespace furn::win::fsml {

struct Script::Impl {
  Skin* skin = nullptr;
  SkinHost* host = nullptr;
  gmMachine machine;
  std::map<std::string, gmFunctionObject*> funcs;
  int usertype = 0;
  IniFile* db = nullptr;
  std::vector<Elem*> constructed;
  unsigned gc_countdown = 10000;
  void speak_errors();
};

namespace {

std::string ansi(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

/// The gm user type that wraps an element. A weak reference: elements outlive the script.
struct UserElem {
  Elem* ptr;
  explicit UserElem(Elem* p) : ptr(p) {}
};

void GM_CDECL elem_destruct(gmMachine*, gmUserObject* obj, gmuint32) {
  delete static_cast<UserElem*>(obj->m_user);
  obj->m_user = nullptr;
}

void GM_CDECL elem_set_dot(gmThread*, gmVariable* ops) {
  auto* e = static_cast<UserElem*>(((gmUserObject*)ops[0].m_value.m_ref)->m_user);
  const char* attr = ((gmStringObject*)ops[2].m_value.m_ref)->GetString();
  const gmVariable rval = ops[1];
  if (e->ptr) {
    switch (rval.m_type) {
      case GM_STRING: e->ptr->set_attr(attr, ((gmStringObject*)rval.m_value.m_ref)->GetString()); break;
      case GM_INT: e->ptr->set_attr(attr, std::to_string(rval.m_value.m_int)); break;
      case GM_FLOAT: {
        char b[32];
        std::snprintf(b, sizeof b, "%f", static_cast<double>(rval.m_value.m_float));
        e->ptr->set_attr(attr, b);
        break;
      }
      default: e->ptr->set_attr(attr, ""); break;
    }
  }
  ops[0] = rval;
}

void GM_CDECL elem_get_dot(gmThread* t, gmVariable* ops) {
  auto* e = static_cast<UserElem*>(((gmUserObject*)ops[0].m_value.m_ref)->m_user);
  const char* attr = ((gmStringObject*)ops[1].m_value.m_ref)->GetString();
  if (e->ptr) {
    if (const std::string* v = e->ptr->attr(attr)) {  // always a string
      ops[0].SetString(t->GetMachine()->AllocStringObject(v->c_str()));
      return;
    }
  }
  ops[0].Nullify();
}

std::string var2str(const gmVariable& var) {
  std::ostringstream ss;
  switch (var.m_type) {
    case GM_INT: ss << var.m_value.m_int; break;
    case GM_FLOAT: ss << var.m_value.m_float; break;
    case GM_STRING: ss << ((gmStringObject*)var.m_value.m_ref)->GetString(); break;
    case GM_NULL: ss << "null"; break;
    case GM_TABLE: {
      gmTableObject* table = ((gmTableObject*)var.m_value.m_ref);
      gmTableIterator iter;
      ss << "{";
      for (gmTableNode* node = table->GetFirst(iter); node; node = table->GetNext(iter)) {
        ss << (iter == 1 ? " " : ", ");
        if (node->m_key.m_type != GM_INT) ss << var2str(node->m_key) << "=";
        if (node->m_value.m_type == GM_STRING) ss << "\"" << var2str(node->m_value) << "\"";
        else ss << var2str(node->m_value);
      }
      ss << " }";
      break;
    }
    default: ss << "USER@" << std::hex << static_cast<unsigned>(var.m_value.m_ref); break;
  }
  return ss.str();
}

Script::Impl* impl_of(gmThread* t) { return static_cast<Script::Impl*>(t->GetMachine()->m_userParam); }

int GM_CDECL lib_tofloat( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   const gmVariable& var = a_thread->Param( 0 );

   float ret = 0.0f;
   switch (var.m_type)
   {
   case GM_INT:
      ret = (float) var.m_value.m_int;
      break;
   case GM_FLOAT:
      ret = var.m_value.m_float;
      break;
   case GM_STRING:
      ret = (float) atof( ((gmStringObject*) var.m_value.m_ref)->GetString( ) );
      break;
   default:
      break;
   }

   a_thread->PushFloat( ret );
   return GM_OK;
}

int GM_CDECL lib_toint( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   const gmVariable& var = a_thread->Param( 0 );

   int ret = 0;
   switch (var.m_type)
   {
   case GM_INT:
      ret = var.m_value.m_int;
      break;
   case GM_FLOAT:
      ret = (int) var.m_value.m_float;
      break;
   case GM_STRING:
      ret = (int) atol( ((gmStringObject*) var.m_value.m_ref)->GetString( ) );
      break;
   default:
      break;
   }

   a_thread->PushInt( ret );
   return GM_OK;
}

int GM_CDECL lib_tostring( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   a_thread->PushNewString( var2str( a_thread->Param( 0 ) ).c_str( ) );
   return GM_OK;
}

int GM_CDECL lib_tochar( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   GM_CHECK_INT_PARAM( ch, 0 );

   char sz[] = { static_cast<char>(ch), '\0' };
   a_thread->PushNewString( sz, 2 );
   return GM_OK;
}

int GM_CDECL lib_totypename( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );

   const char* tn = a_thread->GetMachine( )->GetTypeName( a_thread->Param( 0 ).m_type );
   a_thread->PushNewString( tn );
   
   return GM_OK;
}

int GM_CDECL lib_join( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   GM_CHECK_TABLE_PARAM( table, 0 );
   const char* separator = a_thread->ParamString( 1, " " );

   // Create a string with all the table elements separated by 'separator'.
   std::ostringstream ss;
   gmTableIterator iter;
   for (gmTableNode* node = table->GetFirst( iter ); node;
        node = table->GetNext( iter ))
   {
      if (iter != 1)
         ss << separator;
      ss << var2str( node->m_value );
   }

   a_thread->PushNewString( ss.str( ).c_str( ) );
   return GM_OK;
}

int GM_CDECL lib_map( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 2 );
   GM_CHECK_TABLE_PARAM( table, 0 );
   GM_CHECK_FUNCTION_PARAM( fn, 1 );

   gmMachine* machine = a_thread->GetMachine( );
   table = table->Duplicate( machine );
   gmTableIterator iter;
   gmTableNode* node = table->GetFirst( iter );

   /* Pass each table element to the map function and store the return
      value in its place. */
   while (node)
   {
      gmCall call;
      call.BeginFunction( machine, fn );
      call.AddParam( node->m_value );
      
      int thread_id = GM_INVALID_THREAD;
      call.End( &thread_id );

      if (thread_id != GM_INVALID_THREAD)
      {
         // An exception occurred.
         GM_EXCEPTION_MSG( "map() function encountered an exception." );
         return GM_EXCEPTION;
      }
      
      node->m_value = call.GetReturnedVariable( );

      node = table->GetNext( iter );
   }

   a_thread->PushTable( table );
   return GM_OK;
}

int GM_CDECL lib_slice( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   GM_CHECK_TABLE_PARAM( table, 0 );

   gmMachine* machine = a_thread->GetMachine( );

   /* If no other parameters, just duplicate the table. */
   if (a_thread->GetNumParams( ) == 1)
   {
      a_thread->PushTable( table->Duplicate( machine ) );
      return GM_OK;
   }
   /* Otherwise, do some slicing. */
   gmTableObject* result = machine->AllocTableObject( );
   int result_len = 0;

   const int num_args = a_thread->GetNumParams( );
   for (int arg = 1; arg < num_args; ++arg)
   {
      int off, len;
      {
         GM_CHECK_TABLE_PARAM( table_slice, arg );
         gmVariable t = table_slice->Get( gmVariable( 0 ) );
         off = std::max( (t.m_type == GM_INT) ? t.m_value.m_int : 0, 0 );
         t = table_slice->Get( gmVariable( 1 ) );
         len = (t.m_type == GM_INT) ? t.m_value.m_int : -1;
      }

      // Append the slice to the resultant table.
      gmTableIterator iter;
      gmTableNode* node = table->GetFirst( iter );
      for (int i = 0; i < off && node; node = table->GetNext( iter ), ++i) ;
      for (int i = 0; i != len && node; node = table->GetNext( iter ), ++i)
         result->Set( machine, result_len++, node->m_value );
   }

   a_thread->PushTable( result );
   return GM_OK;
}

int GM_CDECL lib_split( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   GM_CHECK_STRING_PARAM( sz, 0 );
   const char* separator = a_thread->ParamString( 1, " " );
   gmMachine* machine = a_thread->GetMachine( );

   gmTableObject* table = machine->AllocTableObject( );
   const size_t sep_len = strlen( separator );

   string buf;
   const char* f = NULL;
   while (*sz)
   {
      if (f = strstr( sz, separator ))
      {
         size_t len = (size_t) f - (size_t) sz;
         if (len)
         {
            buf.assign( sz, len );
            table->Set( machine, table->Count( ), 
               gmVariable( machine->AllocStringObject( buf.c_str( ), len ) ) );
         }
         sz += len + sep_len;
      }
      else
      {
         buf.assign( sz );
         table->Set( machine, table->Count( ), 
            gmVariable( machine->AllocStringObject( buf.c_str( ), buf.length( ) ) ) );
         sz += buf.length( );
      }
   }

   a_thread->PushTable( table );
   return GM_OK;
}

int GM_CDECL lib_length( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );

   const gmVariable& var = a_thread->Param( 0 );

   int rv;

   switch (var.m_type)
   {
   case GM_STRING:
      rv = ((gmStringObject*) var.m_value.m_ref)->GetLength( );
      break;
   case GM_TABLE:
      rv = ((gmTableObject*) var.m_value.m_ref)->Count( );
      break;
   default:
      rv = 0;
      break;
   }

   a_thread->PushInt( rv );

   return GM_OK;
}

int GM_CDECL lib_dbopen( gmThread* a_thread )
{
   Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;

   script->db->open( true );

   return GM_OK;
}

int GM_CDECL lib_dbclose( gmThread* a_thread )
{
   Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;

   script->db->close( );

   return GM_OK;
}

int GM_CDECL lib_dbread( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   GM_CHECK_STRING_PARAM( field, 0 );
   const char* section = a_thread->ParamString( 1, "" );

   if (*field)
   {
      Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;

      const string& value = script->db->read( field, section );

      a_thread->PushNewString( value.c_str( ) );
   }
   else
      a_thread->PushNewString( "" );

   return GM_OK;
}

int GM_CDECL lib_dbreadat( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   GM_CHECK_INT_PARAM( index, 0 );
   const char* section = a_thread->ParamString( 1, "" );
   Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;
   
   string key;
   const string& value = script->db->read( (size_t) index, &key, section );

   if (!key.length( ))
      a_thread->PushNull( );
   else
   {
      gmTableObject* table = script->machine.AllocTableObject( );
      gmStringObject* str = script->machine.AllocStringObject( key.c_str( ) );
      table->Set( &script->machine, "key", gmVariable( str ) );
      str = script->machine.AllocStringObject( value.c_str( ) );
      table->Set( &script->machine, "value", gmVariable( str ) );
      a_thread->PushTable( table );
   }

   return GM_OK;
}

int GM_CDECL lib_dbwrite( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 2 );
   GM_CHECK_STRING_PARAM( field, 0 );
   GM_CHECK_STRING_PARAM( value, 1 );
   const char* section = a_thread->ParamString( 2, "" );

   if (*field)
   {
      Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;

      script->db->write( field, value, section );
   }

   return GM_OK;
}

int GM_CDECL lib_dbpurge( gmThread* a_thread )
{
   Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;

   script->db->purge( );

   return GM_OK;
}

int GM_CDECL lib_dberase( gmThread* a_thread )
{
   GM_CHECK_NUM_PARAMS( 1 );
   GM_CHECK_STRING_PARAM( field, 0 );
   const char* section = a_thread->ParamString( 1, "" );

   if (*field)
   {
      Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;

      script->db->erase( field, section );
   }

   return GM_OK;
}

int GM_CDECL lib_dberasesection( gmThread* a_thread )
{
   const char* section = a_thread->ParamString( 0, "" );

   Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;
   script->db->eraseSection( section );

   return GM_OK;
}

int GM_CDECL lib_dbcount( gmThread* a_thread )
{
   const char* section = a_thread->ParamString( 0, "" );

   Script::Impl* script = (Script::Impl*) a_thread->GetMachine( )->m_userParam;
   a_thread->PushInt( script->db->count( section ) );

   return GM_OK;
}


int GM_CDECL lib_elemroot(gmThread* a_thread) {
  Script::Impl* s = impl_of(a_thread);
  if (s->skin) a_thread->PushNewUser(new UserElem(s->skin), s->usertype);
  else a_thread->PushNull();
  return GM_OK;
}

int GM_CDECL lib_elemfind(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(1);
  GM_CHECK_STRING_PARAM(id, 0);
  Script::Impl* s = impl_of(a_thread);
  int param_type = 0;
  auto* root = static_cast<UserElem*>(a_thread->ParamUser(1, &param_type));
  Elem* f = (root && param_type == s->usertype && root->ptr) ? root->ptr->find(id) : s->skin->find(id);
  if (f) a_thread->PushNewUser(new UserElem(f), s->usertype);
  else a_thread->PushNull();
  return GM_OK;
}

int GM_CDECL lib_elemrect(gmThread* a_thread) {
  Script::Impl* s = impl_of(a_thread);
  GM_CHECK_NUM_PARAMS(1);
  GM_CHECK_USER_PARAM(UserElem*, s->usertype, elem, 0);
  const Rect r = elem->ptr->rect();
  gmTableObject* t = a_thread->PushNewTable();
  t->Set(&s->machine, "x", gmVariable(r.x));
  t->Set(&s->machine, "y", gmVariable(r.y));
  t->Set(&s->machine, "w", gmVariable(r.w));
  t->Set(&s->machine, "h", gmVariable(r.h));
  return GM_OK;
}

int GM_CDECL lib_modcount(gmThread* a_thread) {
  a_thread->PushInt(static_cast<int>(impl_of(a_thread)->host->mod_count()));
  return GM_OK;
}

int GM_CDECL lib_modinfo(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(1);
  GM_CHECK_INT_PARAM(mod, 0);
  Script::Impl* s = impl_of(a_thread);
  ModInfo info;
  if (mod >= 0 && s->host->mod_info(static_cast<std::size_t>(mod), &info)) {
    gmMachine* m = a_thread->GetMachine();
    gmTableObject* t = a_thread->PushNewTable();
    t->Set(m, "name", gmVariable(m->AllocStringObject(info.name.c_str())));
    t->Set(m, "root", gmVariable(m->AllocStringObject(info.root.c_str())));
    t->Set(m, "thumb", gmVariable(m->AllocStringObject(info.thumb.c_str())));
    t->Set(m, "state", gmVariable(info.state));
    return GM_OK;
  }
  a_thread->PushNull();
  return GM_OK;
}

int GM_CDECL lib_modenable(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(2);
  GM_CHECK_INT_PARAM(mod, 0);
  GM_CHECK_INT_PARAM(onoff, 1);
  if (mod >= 0) impl_of(a_thread)->host->mod_enable(static_cast<std::size_t>(mod), onoff != 0);
  return GM_OK;
}

int GM_CDECL lib_modtouch(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(1);
  GM_CHECK_INT_PARAM(mod, 0);
  if (mod >= 0) impl_of(a_thread)->host->mod_touch(static_cast<std::size_t>(mod));
  return GM_OK;
}

int GM_CDECL lib_modmove(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(2);
  GM_CHECK_INT_PARAM(from, 0);
  GM_CHECK_INT_PARAM(to, 1);
  if (from >= 0 && to >= 0) impl_of(a_thread)->host->mod_move(static_cast<std::size_t>(from), static_cast<std::size_t>(to));
  return GM_OK;
}

int GM_CDECL lib_construct(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(1);
  GM_CHECK_STRING_PARAM(id, 0);
  Script::Impl* s = impl_of(a_thread);
  s->constructed.clear();
  if (s->skin->construct(id)) {
    gmMachine* m = a_thread->GetMachine();
    gmTableObject* table = a_thread->PushNewTable();
    for (std::size_t i = 0; i < s->constructed.size(); ++i) {
      gmUserObject* obj = m->AllocUserObject(new UserElem(s->constructed[i]), s->usertype);
      table->Set(m, static_cast<int>(i), gmVariable(obj));
    }
    s->constructed.clear();
    return GM_OK;
  }
  a_thread->PushNull();
  return GM_OK;
}

std::string joined_params(gmThread* t) {
  std::ostringstream ss;
  for (int i = 0; i < t->GetNumParams(); i++) ss << var2str(t->Param(i));
  return ss.str();
}

int GM_CDECL lib_speak(gmThread* a_thread) {
  impl_of(a_thread)->host->speak(joined_params(a_thread), false);
  return GM_OK;
}
int GM_CDECL lib_errspeak(gmThread* a_thread) {
  impl_of(a_thread)->host->speak(joined_params(a_thread), true);
  return GM_OK;
}
int GM_CDECL lib_command(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(1);
  GM_CHECK_STRING_PARAM(cmd, 0);
  impl_of(a_thread)->host->command(cmd);
  return GM_OK;
}
int GM_CDECL lib_shiftstate(gmThread* a_thread) {
  a_thread->PushInt(impl_of(a_thread)->host->shift_down() ? 1 : 0);
  return GM_OK;
}
int GM_CDECL lib_setcursor(gmThread* a_thread) {
  GM_CHECK_NUM_PARAMS(1);
  GM_CHECK_STRING_PARAM(cursor, 0);
  impl_of(a_thread)->host->set_cursor(cursor);
  return GM_OK;
}
int GM_CDECL lib_print(gmThread* a_thread) {
  log("skin script: " + joined_params(a_thread));
  return GM_OK;
}

bool register_library(gmMachine* machine) {
  static gmFunctionEntry entries[] = {
      {"toFloat", lib_tofloat}, {"toInt", lib_toint}, {"toString", lib_tostring}, {"toChar", lib_tochar},
      {"toTypename", lib_totypename}, {"join", lib_join}, {"map", lib_map}, {"slice", lib_slice}, {"split", lib_split},
      {"length", lib_length}, {"dbOpen", lib_dbopen}, {"dbClose", lib_dbclose}, {"dbRead", lib_dbread},
      {"dbWrite", lib_dbwrite}, {"dbPurge", lib_dbpurge}, {"dbErase", lib_dberase}, {"dbReadAt", lib_dbreadat},
      {"dbCount", lib_dbcount}, {"elemRoot", lib_elemroot}, {"elemFind", lib_elemfind}, {"elemRect", lib_elemrect},
      {"modCount", lib_modcount}, {"modInfo", lib_modinfo}, {"modEnable", lib_modenable}, {"modTouch", lib_modtouch}, {"modMove", lib_modmove},
      {"command", lib_command}, {"construct", lib_construct}, {"print", lib_print}, {"speak", lib_speak},
      {"errSpeak", lib_errspeak}, {"shiftState", lib_shiftstate}, {"setCursor", lib_setcursor},
  };
  machine->RegisterLibrary(entries, static_cast<int>(sizeof entries / sizeof entries[0]));
  return true;
}

}  // namespace

void Script::Impl::speak_errors() {
  gmLog& lg = machine.GetLog();
  const char* sz;
  bool first = true;
  while ((sz = lg.GetEntry(first))) {
    while (*sz == '\r' || *sz == '\n') ++sz;
    while (*sz) {
      const char* c = sz;
      while (*c && *c != '\r' && *c != '\n') ++c;
      if (c != sz) {
        const std::string line(sz, static_cast<std::size_t>(c - sz));
        log("skin script: " + line);
        host->speak(line, true);
      }
      while (*c == '\r' || *c == '\n') ++c;
      sz = c;
    }
  }
}

Script::Script(Skin* skin, SkinHost& host, const std::wstring& script_file, const std::wstring& db_file)
    : impl_(std::make_unique<Impl>()) {
  impl_->skin = skin;
  impl_->host = &host;
  impl_->db = new IniFile(ansi(db_file));
  impl_->machine.m_userParam = impl_.get();
  impl_->machine.SetDebugMode(true);
  impl_->usertype = impl_->machine.CreateUserType("Element");
  if (impl_->usertype != GM_NULL) {
    impl_->machine.RegisterUserCallbacks(impl_->usertype, nullptr, elem_destruct);
    impl_->machine.RegisterTypeOperator(impl_->usertype, O_GETDOT, nullptr, elem_get_dot);
    impl_->machine.RegisterTypeOperator(impl_->usertype, O_SETDOT, nullptr, elem_set_dot);
  }
  register_library(&impl_->machine);

  std::ifstream fs{std::filesystem::path(script_file), std::ios::binary};
  if (!fs) {
    log("skin: no script file " + narrow(script_file));
    return;
  }
  const std::string text((std::istreambuf_iterator<char>(fs)), std::istreambuf_iterator<char>());
  int thread_id = GM_INVALID_THREAD;
  if (impl_->machine.ExecuteString(text.c_str(), &thread_id)) {
    log("skin: the skin script could not be compiled");
    impl_->speak_errors();
  } else if (thread_id != GM_INVALID_THREAD && impl_->machine.GetThread(thread_id)) {
    log("skin: the skin script raised an exception");
    impl_->speak_errors();
  }
}

Script::~Script() {
  delete impl_->db;
}

void Script::tick(unsigned dt) {
  if (impl_->gc_countdown <= dt) {
    impl_->gc_countdown = 10000;
    impl_->machine.CollectGarbage();
  } else {
    impl_->gc_countdown -= dt;
  }
}

void Script::push_constructed(Elem* e) { impl_->constructed.push_back(e); }

int Script::call(Elem* from, const char* name, std::initializer_list<Arg> args) {
  if (!name || !*name) return 0;
  Impl& s = *impl_;
  // Store the function object (not the variable holding it) so later reassignments don't matter.
  gmFunctionObject* fn_obj = nullptr;
  if (const auto f = s.funcs.find(name); f != s.funcs.end()) {
    fn_obj = f->second;
  } else {
    const gmVariable fn_var = s.machine.GetGlobals()->Get(gmVariable(s.machine.AllocStringObject(name)));
    if (fn_var.m_type != GM_FUNCTION || !fn_var.m_value.m_ref) return 0;
    fn_obj = (gmFunctionObject*)fn_var.m_value.m_ref;
    s.funcs[name] = fn_obj;
    fn_obj->Mark(&s.machine, GM_MARK_PERSIST);
  }

  gmCall call;
  if (from) {
    gmVariable var_this(s.machine.AllocUserObject(new UserElem(from), s.usertype));
    call.BeginFunction(&s.machine, fn_obj, var_this);
  } else {
    call.BeginFunction(&s.machine, fn_obj);
  }
  for (const Arg& a : args) {
    switch (a.kind) {
      case Arg::Kind::Int: call.AddParamInt(a.i); break;
      case Arg::Kind::Str: call.AddParamString(a.s.c_str()); break;
      case Arg::Kind::Pos: {
        gmTableObject* t = s.machine.AllocTableObject();
        t->Set(&s.machine, "x", gmVariable(a.p.x));
        t->Set(&s.machine, "y", gmVariable(a.p.y));
        call.AddParamTable(t);
        break;
      }
      case Arg::Kind::Elem: call.AddParamUser(a.e, s.usertype); break;
    }
  }
  int thread_id = GM_INVALID_THREAD;
  call.End(&thread_id);
  if (thread_id != GM_INVALID_THREAD) {
    log("skin: script exception in " + std::string(name));
    s.speak_errors();
    return 0;
  }
  int ret = 0;
  return call.GetReturnedInt(ret) ? ret : 0;
}

}  // namespace furn::win::fsml
