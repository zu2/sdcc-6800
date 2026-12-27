// Philipp Klaus Krause, philipp@informatik.uni-frankfurt.de, pkk@spth.de, 2010 - 2011
//
// (c) 2012 Goethe-Universität Frankfurt
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the
// Free Software Foundation; either version 2, or (at your option) any
// later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
//
// An optimal, polynomial-time register allocator.

//#define DEBUG_RALLOC_DEC // Uncomment to get debug messages while doing register allocation on the tree decomposition.
//#define DEBUG_RALLOC_DEC_ASS // Uncomment to get debug messages about assignments while doing register allocation on the tree decomposition (much more verbose than the one above).

#include "SDCCralloc.hpp"
#include "SDCCsalloc.hpp"

extern "C"
{
  #include "ralloc.h"
  #include "gen.h"
  float drymc6800iCode (iCode *ic);
  iCode *mc6800DecIfx (const iCode *ic);
  bool mc6800_assignment_optimal;
  int mc6800_stack_base;
}

static std::vector<symbol *> fixed_stack_vars;
static int fixed_stack_size;

static short place(reg_t r, int size)
{
  static const short places[] = {
    A_IDX, B_IDX, X_IDX,
    IREG0L_IDX, IREG0H_IDX,
    IREG1_IDX, IREG2_IDX, IREG3_IDX, IREG4_IDX
  };
  return places[r] == B_IDX && size == 2 ? D_IDX : places[r];
}

static int place_bytes(reg_t r, int size)
{
  const reg_info *reg = mc6800_regWithIdx(place(r, size));
  int bytes = 0;

  for(int k = 0; k < reg->size; k++)
    bytes |= 1 << reg->bytes[k];

  return(bytes);
}

template <class I_t>
static void add_operand_conflicts_in_node(const cfg_node &n, I_t &I)
{
}

template <class G_t>
static int operand_reg(const operand *o, const assignment &a, unsigned short int i, const G_t &G)
{
  if(!o || !IS_SYMOP(o))
    return(-1);

  operand_map_t::const_iterator oi = G[i].operands.find(OP_SYMBOL_CONST(o)->key);
  if(oi == G[i].operands.end() || a.global[oi->second] < 0)
    return(-1);

  return(place(a.global[oi->second], OP_SYMBOL_CONST(o)->nRegs));
}

static bool survives_in(const iCode *ic, int idx)
{
  const reg_info *reg = mc6800_regWithIdx(idx);

  for(int k = 0; k < reg->size; k++)
    if(bitVectBitValue(ic->rSurv, reg->bytes[k]))
      return(true);

  return(false);
}

static void assign_symbol(symbol *sym, reg_t r, int size)
{
  if(r < 0)
    {
      for(int k = 0; k < size; k++)
        sym->regs[k] = 0;
      return;
    }

  const reg_info *reg = mc6800_regWithIdx(place(r, size));
  for(int k = 0; k < reg->size; k++)
    sym->regs[k] = mc6800_regWithIdx(reg->bytes[k]);
}

template <class G_t, class I_t>
static void set_surviving_regs(const assignment &a, unsigned short int i, const G_t &G, const I_t &I)
{
  iCode *ic = G[i].ic;

  bitVectClear(ic->rMask);
  bitVectClear(ic->rSurv);

  for (var_t v : G[i].alive)
    {
      if (a.global[v] < 0)
        continue;
      const reg_info *reg = mc6800_regWithIdx (place (a.global[v], I[v].size));
      for (int k = 0; k < I[v].size; k++)
        ic->rMask = bitVectSetBit (ic->rMask, reg->bytes[k]);

      if (G[i].dying.count(v))
        continue;
      if (IC_RESULT(ic) && !POINTER_SET(ic) && IS_SYMOP(IC_RESULT(ic)) && OP_SYMBOL_CONST(IC_RESULT(ic))->key == I[v].v)
        continue;
      for (int k = 0; k < I[v].size; k++)
        ic->rSurv = bitVectSetBit (ic->rSurv, reg->bytes[k]);
    }
}

template <class G_t, class I_t>
static void assign_operand_for_cost(operand *o, const assignment &a, unsigned short int i, const G_t &G, const I_t &I)
{
  if(!o || !IS_SYMOP(o))
    return;
  symbol *sym = OP_SYMBOL(o);
  operand_map_t::const_iterator oi = G[i].operands.find(OP_SYMBOL_CONST(o)->key);
  if(oi == G[i].operands.end())
    return;
  assign_symbol(sym, a.global[oi->second], I[oi->second].size);
  sym->isspilt = (a.global[oi->second] < 0);
}

template <class G_t, class I_t>
static void assign_operands_for_cost(const assignment &a, unsigned short int i, const G_t &G, const I_t &I)
{
  const iCode *ic = G[i].ic;

  assign_operand_for_cost(IC_LEFT(ic), a, i, G, I);
  assign_operand_for_cost(IC_RIGHT(ic), a, i, G, I);
  assign_operand_for_cost(IC_RESULT(ic), a, i, G, I);

  if(ic->op == SEND && (ic->builtinSEND || ic->next && ic->next->op == SEND))
    {
      assign_operands_for_cost(a, *(adjacent_vertices(i, G).first), G, I);
    }
}

// Cost function.

template <class G_t, class I_t>
static float instruction_cost(const assignment &a, unsigned short int i, const G_t &G, const I_t &I)
{
  iCode *ic = G[i].ic;
  float c;

  wassert (TARGET_IS_MC6800);

#if 0
  std::cout << "Calculating at cost at ic " << ic->key << " for: ";
  for(unsigned int i = 0; i < boost::num_vertices(I); i++)
  {
  	std::cout << "(" << i << ", " << int(a.global[i]) << ") ";
  }
  std::cout << "\n";
  std::cout.flush();
#endif

  if(ic->generated)
    return(0.0f);

  set_surviving_regs(a, i, G, I);

  if (ic->op == CALL && IS_SYMOP (IC_LEFT (ic)) &&
      !strcmp (OP_SYMBOL (IC_LEFT (ic))->name, "__setjmp") &&
      (survives_in (ic, A_IDX) || survives_in (ic, B_IDX)))
    return std::numeric_limits<float>::infinity();

  if (ic->op == PCALL && ic->prev && ic->prev->op == SEND && operand_reg (IC_LEFT (ic), a, i, G) == D_IDX)
    return std::numeric_limits<float>::infinity();

  if (ic->op == SEND && ic->prev && ic->prev->op == SEND)
    return 0.0f;

  if(ic->op == RECEIVE && ic->next && ic->next->op == RECEIVE && operand_reg(IC_RESULT(ic), a, i, G) == A_IDX)
    return(std::numeric_limits<float>::infinity());

  if (ic->op == JUMPTABLE && survives_in (ic, X_IDX) &&
      survives_in (ic, A_IDX) && survives_in (ic, B_IDX))
    return std::numeric_limits<float>::infinity ();

  if(ic->op == INLINEASM && (survives_in(ic, D_IDX) || survives_in(ic, X_IDX)))
    return(std::numeric_limits<float>::infinity());

  switch(ic->op)
    {
    // Register assignment doesn't matter for these:
    case FUNCTION:
    case ENDFUNCTION:
    case LABEL:
    case GOTO:
    case INLINEASM:
      return(0.0f);
    case '!':
    case UNARYMINUS:
    case '+':
    case '-':
    case '^':
    case '|':
    case BITWISEAND:
    case IPUSH:
    case IPUSH_VALUE_AT_ADDRESS:
    case CALL:
    case PCALL:
    case RETURN:
    case '*':
    case '/':
    case '%':
    case '>':
    case '<':
    case LE_OP:
    case GE_OP:
    case EQ_OP:
    case NE_OP:
    case AND_OP:
    case OR_OP:
    case GETABIT:
    case GETBYTE:
    case GETWORD:
    case ROT:
    case LEFT_OP:
    case RIGHT_OP:
    case GET_VALUE_AT_ADDRESS:
    case '=':
    case IFX:
    case ADDRESS_OF:
    case JUMPTABLE:
    case CAST:
    case RECEIVE:
    case SEND:
    case DUMMY_READ_VOLATILE:
    case CRITICAL:
    case ENDCRITICAL:
      assign_operands_for_cost(a, i, G, I);
      if (mc6800DecIfx (ic))
        set_surviving_regs (a, *adjacent_vertices(i, G).first, G, I);
      c = drymc6800iCode(ic);
      ic->generated = false;
      return(c);
    default:
      wassertl (0, "Unknown iCode");
      return(0.0f);
    }
}

template <class G_t, class I_t>
static bool assignment_hopeless(const assignment &a, unsigned short int i, const G_t &G, const I_t &I, const var_t lastvar)
{
  reg_t r = a.global[lastvar];

  const short idx = place(r, I[lastvar].size);
  if (I[lastvar].size != mc6800_regWithIdx(idx)->size)
    return (true);

  if (I[lastvar].survives_call && idx != A_IDX && idx != B_IDX && idx != D_IDX)
    return (true);
  if (idx == IREG1_IDX && I[lastvar].pointer)
    return (true);
  if ((idx == IREG2_IDX || idx == IREG3_IDX) && !I[lastvar].pointer)
    return (true);

  const int bytes = place_bytes(r, I[lastvar].size);
  varset_t::const_iterator w, w_end;
  for(w = a.local.begin(), w_end = a.local.end(); w != w_end; ++w)
    {
      reg_t s = a.global[*w];
      if(s != r && (place_bytes(s, I[*w].size) & bytes) && boost::edge(*w, lastvar, I).second)
        return(true);
    }

  return(false);
}

template <class T_t>
static void get_best_local_assignment_biased(assignment &a, typename boost::graph_traits<T_t>::vertex_descriptor t, const T_t &T)
{
  a = *T[t].assignments.begin();

  varset_t newlocal;
  std::set_union(T[t].alive.begin(), T[t].alive.end(), a.local.begin(), a.local.end(), std::inserter(newlocal, newlocal.end()));
  a.local = newlocal;
}

template <class G_t, class I_t>
static float rough_cost_estimate(const assignment &a, unsigned short int i, const G_t &G, const I_t &I)
{
  return(0.0f);
}

// Code for another ic is generated when generating this one. Mark the other as generated.
static void extra_ic_generated(iCode *ic)
{
  if (iCode *ifx = mc6800DecIfx (ic))
    {
      ifx->generated = true;
      return;
    }
  if(IS_CONDITIONAL (ic) || IS_BITWISE_OP (ic) || ic->op == GET_VALUE_AT_ADDRESS)
    {
      iCode *ifx;
      if (ic->op == GET_VALUE_AT_ADDRESS && getSize(operandType(IC_RESULT (ic))) > 1 && IS_BITVAR (getSpec (operandType (IC_RESULT (ic)))))
        return;
      if (ifx = ifxForOp (IC_RESULT (ic), ic))
        {
          OP_SYMBOL (IC_RESULT (ic))->for_newralloc = false;
          OP_SYMBOL (IC_RESULT (ic))->regType = REG_CND;
          ifx->generated = true;
        }
    }
}

struct mc6800_con_node : con_node
{
  bool pointer = false;
  bool survives_call = false;
};

template <class T_t, class G_t, class I_t>
static void tree_dec_ralloc(T_t &T, G_t &G, const I_t &I)
{
  boost::adjacency_matrix<boost::undirectedS, mc6800_con_node> I2(boost::num_vertices(I));
  for(unsigned int i = 0; i < boost::num_vertices(I); i++)
    {
      I2[i].v = I[i].v;
      I2[i].byte = I[i].byte;
      I2[i].size = I[i].size;
      I2[i].name = I[i].name;
      const symbol *sym = static_cast<symbol *> (hTabItemWithKey (liveRanges, I[i].v));
      I2[i].pointer = IS_PTR (sym->type);
    }
  typename boost::graph_traits<I_t>::edge_iterator e, e_end;
  for(boost::tie(e, e_end) = boost::edges(I); e != e_end; ++e)
    add_edge(boost::source(*e, I), boost::target(*e, I), I2);

  for (unsigned int i = 0; i < boost::num_vertices(G); i++)
    {
      const iCode *ic = G[i].ic;
      if (ic->generated || (ic->op != CALL && ic->op != PCALL))
        continue;

      for (var_t v : G[i].alive)
        {
          if (G[i].dying.count(v))
            continue;
          if (IC_RESULT(ic) && IS_SYMOP(IC_RESULT(ic)) && OP_SYMBOL_CONST(IC_RESULT(ic))->key == I[v].v)
            continue;
          I2[v].survives_call = true;
        }
    }

  const auto root = find_root (T);
  assignment ac;
  mc6800_assignment_optimal = true;
  tree_dec_ralloc_nodes (T, root, G, I2, ac, &mc6800_assignment_optimal);

  const assignment &winner = T[root].assignments.front ();

#ifdef DEBUG_RALLOC_DEC
  std::cout << "Winner: ";
  for(unsigned int i = 0; i < boost::num_vertices(I); i++)
  {
  	std::cout << "(" << i << ", " << int(winner.global[i]) << ") ";
  }
  std::cout << "\n";
  std::cout << "Cost: " << winner.s << "\n";
  std::cout.flush();
#endif

  // Todo: Make this an assertion
  if(winner.global.size() != boost::num_vertices(I))
    {
      std::cerr << "ERROR: No Assignments at root\n";
      exit(-1);
    }

  for(unsigned int v = 0; v < boost::num_vertices(I); v++)
    {
      symbol *sym = (symbol *)(hTabItemWithKey(liveRanges, I[v].v));
      assign_symbol(sym, winner.global[v], I[v].size);
      if(winner.global[v] < 0)
        mc6800SpillThis(sym);
      else
        sym->isspilt = false;
    }

  for(unsigned int i = 0; i < boost::num_vertices(G); i++)
    set_surviving_regs(winner, i, G, I);
}

static void make_value_graph(cfg_t &G, con_t &I)
{
  std::vector<var_t> value_of(boost::num_vertices(I));
  var_t n = -1;
  for(var_t v = 0; v < (var_t)boost::num_vertices(I); v++)
    {
      if(I[v].byte == 0)
        n++;
      value_of[v] = n;
    }

  con_t J(n + 1);
  for(var_t v = 0; v < (var_t)boost::num_vertices(I); v++)
    if(I[v].byte == 0)
      J[value_of[v]] = I[v];
  boost::graph_traits<con_t>::edge_iterator e, e_end;
  for(boost::tie(e, e_end) = boost::edges(I); e != e_end; ++e)
    if(value_of[boost::source(*e, I)] != value_of[boost::target(*e, I)])
      boost::add_edge(value_of[boost::source(*e, I)], value_of[boost::target(*e, I)], J);
  I = J;

  for(unsigned int i = 0; i < boost::num_vertices(G); i++)
    {
      cfg_alive_t alive;
      for(cfg_alive_t::const_iterator v = G[i].alive.begin(); v != G[i].alive.end(); ++v)
        alive.push_back(value_of[*v]);
      alive.erase(std::unique(alive.begin(), alive.end()), alive.end());
      G[i].alive = alive;

      cfg_dying_t dying;
      for(cfg_dying_t::const_iterator v = G[i].dying.begin(); v != G[i].dying.end(); ++v)
        dying.insert(value_of[*v]);
      G[i].dying = dying;

      operand_map_t operands;
      for(operand_map_t::const_iterator oi = G[i].operands.begin(); oi != G[i].operands.end(); ++oi)
        if(operands.find(oi->first) == operands.end())
          operands.insert(std::pair<int, var_t>(oi->first, value_of[oi->second]));
      G[i].operands = operands;
    }
}

// Share equal-sized spill locations in non-reentrant functions.
static void merge_spill_locations(const scon_t &SI)
{
  std::vector<std::vector<var_t>> spills;

  for(var_t v = 0; v < (var_t)boost::num_vertices(SI); v++)
    {
      symbol *sym = SI[v].sym;
      if(!sym->isspilt || !sym->stackSpil || !sym->usl.spillLoc)
        continue;

      symbol *sloc = sym->usl.spillLoc;
      if(sloc->allocreq != 1 || sloc->addrtaken || sloc->_isparm || IS_AGGREGATE(sloc->type))
        continue;

      for(auto &vars : spills)
        {
          symbol *other = SI[vars.front()].sym->usl.spillLoc;
          if(getSize(other->type) != getSize(sloc->type) || SPEC_OCLS(other->etype) != SPEC_OCLS(sloc->etype))
            continue;

          if(std::any_of(vars.begin(), vars.end(), [&](var_t u) {
               const auto edge = boost::edge(u, v, SI);
               return edge.second && !SI[edge.first].alignment_conflict_only;
             }))
            continue;

          deleteSetItem(&sloc->usl.itmpStack, sym);
          sloc->allocreq--;
          sym->usl.spillLoc = other;
          addSetHead(&other->usl.itmpStack, sym);
          other->allocreq++;
          vars.push_back(v);
          break;
        }

      if(sym->usl.spillLoc == sloc)
        spills.push_back({v});
    }
}

void mc6800_placeFixedStackVars (void)
{
  fixed_stack_vars.clear ();
  fixed_stack_size = 0;
  mc6800_stack_base = 0;

  if (!currFunc || !(options.stackAuto || IFFUNC_ISREENT (currFunc->type)))
    return;

  for (symbol *sym = static_cast<symbol *>(setFirstItem (istack->syms)); sym; sym = static_cast<symbol *>(setNextItem (istack->syms)))
    {
      if (sym->_isparm || sym->for_newralloc)
        continue;
      if (!(IS_AGGREGATE (sym->type) || (sym->allocreq && (sym->addrtaken || isVolatile (sym->type)))))
        continue;

      fixed_stack_vars.push_back (sym);
      fixed_stack_size += getSize (sym->type) + sym->flexArrayLength;
    }

  std::stable_sort (fixed_stack_vars.begin (), fixed_stack_vars.end (),
    [](const symbol *a, const symbol *b)
      {
        return getSize (a->type) + a->flexArrayLength
             < getSize (b->type) + b->flexArrayLength;
      });

  int kpos = 0;
  for (symbol *sym : fixed_stack_vars)
    {
      SPEC_STAK (sym->etype) = sym->stack = kpos - fixed_stack_size;
      kpos += getSize (sym->type) + sym->flexArrayLength;
    }
  mc6800_stack_base = fixed_stack_size;
}

iCode *mc6800_ralloc2_cc(ebbIndex *ebbi, int call_stack_size)
{
#ifdef DEBUG_RALLOC_DEC
  std::cout << "Processing " << (currFunc ? currFunc->name : "[NOFUNC]") << " from " << dstFileName << "\n"; std::cout.flush();
#endif

  cfg_t control_flow_graph;

  con_t conflict_graph;

  const bool stack_auto = currFunc && (options.stackAuto || IFFUNC_ISREENT (currFunc->type));
  port->num_regs = stack_auto ? 9 : 8;
  iCode *ic = create_cfg(control_flow_graph, conflict_graph, ebbi);

  make_value_graph(control_flow_graph, conflict_graph);

  if (optimize.genconstprop)
    recomputeValinfos (ic, ebbi, "_2");

  guessCounts(ic, ebbi);

  if(options.dump_graphs)
    dump_cfg(control_flow_graph);

  if(options.dump_graphs)
    dump_con(conflict_graph);

  tree_dec_t tree_decomposition;

  get_nice_tree_decomposition(tree_decomposition, control_flow_graph);

  alive_tree_dec(tree_decomposition, control_flow_graph);

  good_re_root(tree_decomposition);
  nicify(tree_decomposition);
  alive_tree_dec(tree_decomposition, control_flow_graph);

  if(options.dump_graphs)
    dump_tree_decomposition(tree_decomposition);

  guessCounts (ic, ebbi);

  tree_dec_ralloc(tree_decomposition, control_flow_graph, conflict_graph);

  mc6800RegFix(ebbi->bbOrder, ebbi->count);

  scon_t stack_conflict_graph;

  set_spilt(control_flow_graph, conflict_graph, stack_conflict_graph);

  std::map<const symbol *, var_t> sindex;

  for(var_t v = 0; v < (var_t)boost::num_vertices(stack_conflict_graph); v++)
    sindex[stack_conflict_graph[v].sym] = v;
  for(unsigned int i = 0; i < boost::num_vertices(control_flow_graph); i++)
    {
      const iCode *gic = control_flow_graph[i].ic;

      if(gic->op != GETWORD || !IS_SYMOP(IC_RESULT(gic)) || !IS_SYMOP(IC_LEFT(gic)))
        continue;
      auto result = sindex.find(OP_SYMBOL(IC_RESULT(gic)));
      auto left = sindex.find(OP_SYMBOL(IC_LEFT(gic)));
      if(result == sindex.end() || left == sindex.end())
        continue;
      const auto edge = boost::add_edge(result->second, left->second, stack_conflict_graph).first;
      stack_conflict_graph[edge].alignment_conflict_only = false;
    }

  if (stack_auto)
    {
      std::set<var_t, std::greater<var_t> > fixed_vertices;
      for(symbol *sym : fixed_stack_vars)
        {
          wassert(sindex.find(sym) != sindex.end());
          fixed_vertices.insert(sindex[sym]);
        }
      for(var_t v : fixed_vertices)
        {
          clear_vertex(v, stack_conflict_graph);
          remove_vertex(v, stack_conflict_graph);
        }

      mergeSpiltParms(stack_conflict_graph);
      chaitin_salloc(stack_conflict_graph);

      currFunc->stack += fixed_stack_size;
      SPEC_STAK (currFunc->etype) += fixed_stack_size;
    }
  else if(currFunc)
    merge_spill_locations(stack_conflict_graph);

  if (currFunc && currFunc->stack + call_stack_size > 255)
    mc6800_far_frame = true;

  if (stack_auto)
    {
      if (mc6800_far_frame)
        {
          // Place spill slots below fixed variables.
          std::set<symbol *> slots;
          for (var_t v = 0; v < (var_t)boost::num_vertices (stack_conflict_graph); v++)
            {
              symbol *sym = stack_conflict_graph[v].sym;
              symbol *slot = (sym->isspilt && sym->usl.spillLoc) ? sym->usl.spillLoc : sym;
              slots.insert (slot);
            }
          for (symbol *slot : slots)
            SPEC_STAK (slot->etype) = slot->stack -= fixed_stack_size;
        }
      else
        for (symbol *sym : fixed_stack_vars)
          SPEC_STAK (sym->etype) = sym->stack += mc6800_stack_base - currFunc->stack;

      mc6800_stack_base = currFunc->stack;

      if(options.dump_graphs)
        dump_scon(stack_conflict_graph);
    }

  return(ic);
}

