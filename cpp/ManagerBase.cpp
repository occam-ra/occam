#define _CRT_SECURE_NO_WARNINGS
#define _USE_MATH_DEFINES
#define _CRT_NONSTDC_NO_WARNINGS
#define _CRT_NONSTDC_NO_DEPRECATE
#pragma warning(disable: 4996)
#pragma warning(disable: 4244)
/*
 * Copyright Â© 1990 The Portland State University OCCAM Project Team
 * [This program is licensed under the GPL version 3 or later.]
 * Please see the file LICENSE in the source
 * distribution of this software for license terms.
 */

/*
 * Copyright Â© 1990 The Portland State University OCCAM Project Team
 * [This program is licensed under the GPL version 3 or later.]
 * Please see the file LICENSE in the source
 * distribution of this software for license terms.
 */
#include <cmath>
#include <utility>
// #include <gmp.h> // Disabled for Windows
#include "Input.h"
#include "Key.h"
#include "ManagerBase.h"
#include "OccamMath.h"
#include "Model.h"
#include "ModelCache.h"
#include "Options.h"
#include "RelCache.h"
#include "Relation.h"
#include "StateConstraint.h"
#include "VariableList.h"
#include "_Core.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

// Windows compatibility
#ifdef _WIN32
    #include <io.h>
    #include <process.h>
    #define strcasecmp _stricmp
    #define strncasecmp _strnicmp
    #pragma warning(disable: 4996)
    #ifndef M_LN2
    #define M_LN2 0.693147180559945309417
    #endif
    // Windows stub for backtrace_symbols_fd (no execinfo available)
    #define backtrace_symbols_fd(trace, size, fd) do { \
        fprintf(stderr, "[Windows] Stack trace not available\n"); \
    } while(0)
#else
    #include <unistd.h>    // for STDERR_FILENO
    #include <cxxabi.h>
    #include <execinfo.h>
#endif


using std::min;
using std::make_pair;
using std::pair;

constexpr char* errorReportingTip = 
"For help resolving this error,"
" please send an email to 'h.forrest.alexander@gmail.com'"
" including a copy of the OCCAM output so far and your input data.";


void segfault_handler(int sig) {
#ifdef _WIN32
    fflush(stdout);
    fflush(stderr);
    fprintf(stderr, "Error: segmentation fault (Windows).\n");
    fprintf(stderr, "%s\n", errorReportingTip); 
    exit(1);
#else
	static const size_t trace_n = 256;
	void* trace[256];
    size_t size = backtrace(trace, 256);
    fflush(stdout);
    fflush(stderr);
    fprintf(stderr, "Error: segmentation fault.\n"
            "Partial stack trace follows.<br/>\n\n");
    backtrace_symbols_fd(trace, std::min<size_t>(20, size), STDERR_FILENO);
    fprintf(stderr, "\n<br/>End stack trace.<br/>\n\n");
    fprintf(stderr, "%s\n", errorReportingTip); 
    exit(1);
#endif
}

void fpe_handler(int sig) {
#ifdef _WIN32
    fflush(stdout);
    fflush(stderr);
    fprintf(stderr, "ERROR: floating point exception (Windows).\n");
    fprintf(stderr, "%s\n", errorReportingTip);  
    exit(1);
#else
	static const size_t trace_n = 256;
	void* trace[256];
    size_t size = backtrace(trace, 256);
    fflush(stdout);
    fflush(stderr);
    fprintf(stderr, "ERROR: floating point exception (likely due to a numerical inaccuracy).\n"
            "Partial stack trace follows.\n\n<br/>");
    backtrace_symbols_fd(trace, std::min<size_t>(20, size), STDERR_FILENO);
    fprintf(stderr, "<br/>\nEnd stack trace.\n\n<br/>");
    fprintf(stderr, "%s\n", errorReportingTip);  
    exit(1);
#endif
}

const int defaultRelSize = 10;

//#define LOG_PROJECTIONS
#ifdef LOG_PROJECTIONS
static FILE *projfd = NULL;
void logProjection(const char *name)
{
    if (projfd == NULL) projfd = fopen("projections.log", "w");
    if (projfd == NULL) return;
    fprintf(projfd, "%s\n", name);
    fflush(projfd);
}
#else
void logProjection(const char *name) {
}
#endif

ManagerBase::ManagerBase(VariableList *vars, Table *input) :
        varList(vars), inputData(input), keysize(vars ? vars->getKeySize() : 0) {
    signal(SIGSEGV, segfault_handler);
  
// TODO: figure out exactly how zealous these checks can be  
//    feenableexcept(FE_DIVBYZERO | FE_INVALID | FE_OVERFLOW);
//    signal(SIGFPE, fpe_handler);

    topRef = bottomRef = refModel = NULL;
    relCache = new RelCache;
    modelCache = new ModelCache;
    sampleSize = 0;
    testSampleSize = 0;
    options = new Options();
    inputH = -1;
    stateSpaceSize = 0;
    dataLines = 0;
    fitTable1 = NULL;
    fitTable2 = NULL;
    projTable = NULL;
    inputData = testData = NULL;
    DVOrder = NULL;
    searchDirection = Direction::Ascending;
    useInverseNotation = 0;
    valuesAreFunctions = false;
    intersectArray = NULL;
    intersectCount = 0;
    intersectMax = 1;
    functionConstant = 0;
    negativeConstant = 0;
    signal(SIGSEGV, segfault_handler);
}

void ManagerBase::setAlphaThreshold(double thresh)
{
	alpha_threshold = thresh;
}



ManagerBase::~ManagerBase() {
    if (testData) delete testData;
    if (fitTable1) delete fitTable1;
    if (fitTable2) delete fitTable2;
    if (projTable) delete projTable;
    if (intersectArray) delete[] intersectArray;
    if (DVOrder) delete[] DVOrder;
    delete options;
    delete modelCache;
    delete relCache;
    if (varList) delete varList;
}

// Anjali..
// this function calculates the number of state constraints imposed by a particular relation which
// has variables as are present in the varindices list and state constraints as present in the
// stateindices list, a state value of -1 implies a dont_care value
long ManagerBase::calcStateConstSize(int varcount, int *varindices, int *stateindices) {
    long size = 1;
    Variable *var;
    if (varindices == NULL || stateindices == NULL)
        return -1;
    for (int i = 0; i < varcount; i++) {
        if (stateindices[i] == DONT_CARE) {
            var = varList->getVariable(varindices[i]);
            size *= var->cardinality;
        }
    }
    return size;
}

//--add the constraints for a relation
int ManagerBase::addConstraint(int varcount, int *varindices, int *stateindices, int* stateindices_c,
        KeySegment* start1, Relation *rel) {
    Variable *var;
    int keysize = getKeySize();
    int count = varcount - 1;
    int card = 0;
    //get card
    while (stateindices[count] != DONT_CARE) {
        count--;
        if (count < 0)
            return 0;
    }
    start: var = varList->getVariable(varindices[count]);
    card = var->cardinality;
    if (stateindices_c[count] == (card - 1)) {
        stateindices_c[count] = 0x00;
        count--;
        if (count >= 0) {
            while (stateindices[count] != DONT_CARE) {
                count--;
                if (count < 0)
                    return 0;
            }
            goto start;
        } else {
            return 0;
        }
    } else {
        stateindices_c[count]++;
        Key::buildKey(start1, keysize, varList, varindices, stateindices_c, varcount);
        rel->getStateConstraints()->addConstraint(start1);
        addConstraint(varcount, varindices, stateindices, stateindices_c, start1, rel);
        return 0;
    }
}

//-- look in relCache and, if not found, make a new relation and store in relCache
// *** warning: this function sorts varindices in place ***
Relation *ManagerBase::getRelation(int *input_vars, int varcount, bool make_project, int *input_states) {
    int* varindices = new int[varcount];
    memcpy(varindices, input_vars, varcount * sizeof(int));
    int* stateindices = NULL;
    if (input_states != NULL) {
        stateindices = new int[varcount];
        memcpy(stateindices, input_states, varcount * sizeof(int));
    }
    long stateconstsz = 0;
    Relation::sort(varindices, varcount, stateindices);
    int keysize = getKeySize();
    Relation *rel;
    if (stateindices != NULL) {
        int *stateindices1 = new int[varcount];
        KeySegment* mask = new KeySegment[keysize];
        KeySegment* start1 = new KeySegment[keysize];
        memset(stateindices1, 0, varcount * sizeof(int));
        memset(mask, 0, keysize * sizeof(KeySegment));
        memset(start1, 0, keysize * sizeof(KeySegment));
        Key::buildMask(mask, keysize, varList, varindices, varcount);
        Key::buildMask(start1, keysize, varList, varindices, varcount);
        stateconstsz = calcStateConstSize(varcount, varindices, stateindices);
        rel = new Relation(varList, varList->getVarCount(), keysize, stateconstsz);
        for (int i = 0; i < varcount; i++) {
            rel->addVariable(varindices[i], stateindices[i]);
        }
        if (!relCache->addRelation(rel)) {
            Relation *cached_rel = relCache->findRelation(rel->getPrintName());
            delete rel;
            rel = cached_rel;
        } else {
            //make starting constraint
            for (int i = 0; i < varcount; i++) {
                if (stateindices[i] == DONT_CARE) {
                    stateindices1[i] = 0x00;
                } else {
                    stateindices1[i] = stateindices[i];
                }
            }
            //build the first constraint and then loop
            Key::buildKey(start1, keysize, varList, varindices, stateindices1, varcount);
            rel->getStateConstraints()->addConstraint(start1);
            addConstraint(varcount, varindices, stateindices, stateindices1, start1, rel);
        }
        delete[] start1;
        delete[] mask;
        delete[] stateindices1;
        delete[] stateindices;
    } else {
        rel = new Relation(varList, varList->getVarCount());
        for (int i = 0; i < varcount; i++) {
            rel->addVariable(varindices[i]);
        }
        if (!relCache->addRelation(rel)) {
            Relation *cached_rel = relCache->findRelation(rel->getPrintName());
            delete rel;
            rel = cached_rel;
        }
    }
    if (make_project) {
        makeProjection(rel);
    }
    delete[] varindices;
    return rel;
}

// "skip" is the index of the variable in the varList
Relation *ManagerBase::getChildRelation(Relation *rel, int skip, bool makeProject, int *stateindices) {
    int order = rel->getVariableCount();
    int *varindices = new int[order];
    int slot = 0;
    Relation *newRel = NULL;
    for (int i = 0; i < order; i++) {
        //-- build a list of all variables but skip
        if (rel->getVariable(i) != skip)
            varindices[slot++] = rel->getVariable(i);
    }
    //-- build and cache the relation
    newRel = getRelation(varindices, order - 1, makeProject, stateindices);
    delete varindices;
    return newRel;
}

// This function is a special case of the other makeProjection(), further below.
// It projects the input data into the table for a relation.
bool ManagerBase::makeProjection(Relation *rel) {
    if (rel->getTable())
        return true; // table already computed

    //-- create the projection data for a given relation. Go through
    //-- the inputData, and for each tuple, sum it into the table for the relation.
    long long start_size = rel->getNC();
    if ((inputData->getTupleCount() < start_size) || (start_size <= 0)) {
        start_size = inputData->getTupleCount();
    }
    //logProjection(rel->getPrintName());
    Table *table = new Table(keysize, start_size);
    rel->setTable(table);
    makeProjection(inputData, table, rel);
    return true;
}

// This function projects the data in table t1 into (empty) table t2, based on the relation.
bool ManagerBase::makeProjection(Table *t1, Table *t2, Relation *rel) {
    //-- create the projection data for a given relation. Go through
    //-- the inputData, and for each tuple, sum it into the table for the relation.
    long long count = t1->getTupleCount();
    t2->reset(keysize); // reset the output table
    KeySegment *key = new KeySegment[keysize];
    KeySegment *mask = rel->getMask();
    long i, j, k;
    double value;

    bool is_match = false;  // for state-based
    double remainder = 0;   // for state-based
    long c_count;            // for state-based
    KeySegment *const_k;  // for state-based
    if (rel->isStateBased()) { // for state-based
        c_count = rel->getStateConstraints()->getConstraintCount();
        makeSbExpansion(rel, t2);
    }
    for (i = 0; i < count; i++) {
        t1->copyKey(i, key);
        value = t1->getValue(i);
        //-- set all the variables in the key to dont_care if they don't exist in the relation
        for (k = 0; k < keysize; k++) {
            key[k] |= mask[k];
        }
        if (!rel->isStateBased()) {
            t2->sumTuple(key, value);
        } else {
            // state based, so if the key matches one of the constraints we keep it,
            // otherwise add it to the remainder to be split up later
            for (j = 0; j < c_count; j++) {
                is_match = false;
                const_k = rel->getStateConstraints()->getConstraint(j);
                if (Key::compareKeys(key, const_k, keysize) == 0) {
                    is_match = true;
                    break;
                }
            }
            if (is_match) {
                t2->sumTuple(key, value);
            } else {
                remainder += value;
            }
        }
    }
    if (rel->isStateBased()) {
        // now, for SB relations, spread remainder through unused cells
        count = t2->getTupleCount();
        double spread = remainder / (count - c_count);
        for (i = 0; i < count; i++) {
            is_match = false;
            for (j = 0; j < c_count; j++) {
                const_k = rel->getStateConstraints()->getConstraint(j);
                if (Key::compareKeys(t2->getKey(i), const_k, keysize) == 0) {
                    is_match = true;
                    break;
                }
            }
            if (is_match == false) {
                t2->setValue(i, spread);
            }
        }
    }
    t2->sort();
    delete[] key;
    return true;
}

bool ManagerBase::makeMaxProjection(Table *qt, Table *maxpt, Table *inputData, Relation *indRel,
        Relation *depRel, double *missedValues) {
    //-- create the max projection data for the IV relation, used for computing percent correct.
    //-- Two new tables are created. maxqt contains a tuple for each distinct IV state,
    //-- and the q value from the qt table. maxpt contains a corresponding tuple for each distinct
    //-- IV state, and the p value (from the input data).
    //-- A pass is made through the qt table, and for each tuple, it is checked against the
    //-- maxqt table. If it has not been added yet, or if its q value is greater than the value
    //-- already present on the matching tuple in maxqt, then both the maxqt tuple and the maxpt
    //-- tuples are updated. At the end, maxpt has a tuple for each IV state, and the p value
    //-- for the specific IV,DV state which corresponds to the greatest q value across the DV
    //-- states for that IV state.
    if (qt == NULL || maxpt == NULL || indRel == NULL || depRel == NULL)
        return false;
    long long count = qt->getTupleCount();
    Table *maxqt = new Table(keysize, count);
    Table *dvt = new Table(keysize, count);
    maxpt->reset(keysize); // reset the output table
    KeySegment *key = new KeySegment[keysize];
    KeySegment *mask = indRel->getMask();
    long long i, pindex, maxqindex, maxpindex, dvindex;
    int k;
    double qvalue, pvalue, maxqvalue;
    int qdv, pdv, maxdv;
    int defaultDV = getDefaultDVIndex();
    for (i = 0; i < count; i++) {
        qt->copyKey(i, key);
        qvalue = qt->getValue(i);
        pindex = inputData->indexOf(key);
        pvalue = 0.0;
        if (pindex >= 0)
            pvalue = inputData->getValue(pindex);
        qdv = Key::getKeyValue(key, keysize, varList, varList->getDV());
        //-- set up key to match just IVs
        for (k = 0; k < keysize; k++)
            key[k] |= mask[k];
        maxqindex = maxqt->indexOf(key);
        maxpindex = maxpt->indexOf(key);
        dvindex = dvt->indexOf(key);
        if (maxqindex >= 0 && maxpindex >= 0) {
            //-- we already saw this IV state; see if the q value is greater
            maxqvalue = maxqt->getValue(maxqindex);
            if (std::fabs(maxqvalue - qvalue) < DBL_EPSILON) {
                // Break any ties by checking the order of the DV values
                maxdv = (int) dvt->getValue(dvindex);
                if (getDvOrder(qdv) < getDvOrder(maxdv)) {
                    maxqt->setValue(maxqindex, qvalue);
                    maxpt->setValue(maxpindex, pvalue);
                    dvt->setValue(dvindex, (double) qdv);
                }
            } else if (maxqvalue < qvalue) {
                maxqt->setValue(maxqindex, qvalue);
                maxpt->setValue(maxpindex, pvalue);
                dvt->setValue(dvindex, (double) qdv);
            }
        } else {
            //-- new IV state; add to both tables
            //-- we have to call indexOf again to get the position, then do the insert
            maxqt->insertTuple(key, qvalue, maxqt->indexOf(key, false));
            maxpt->insertTuple(key, pvalue, maxpt->indexOf(key, false));
            dvt->insertTuple(key, (double) qdv, dvt->indexOf(key, false));
        }
    }

    //-- Add in entries for the default rule (i.e., if the model doesn't predict
    //-- a DV value for a particular IV, then just use the most likely DV value).
    //-- To do this we go through the inputData and find tuples for which (a) the IV
    //-- state does not exist in maxpt, and (b) where the DV value is the most likely value.
    //-- These are the inputData tuples which are predicted correctly by the default rule.
    //-- Their probabilities need to be accounted for.
    if (missedValues != NULL) {
        long long index;
        double value;
        count = inputData->getTupleCount();
        (*missedValues) = 0;
        for (i = 0; i < count; i++) {
            inputData->copyKey(i, key);
            for (k = 0; k < keysize; k++)
                key[k] |= mask[k];
            if (maxpt->indexOf(key) >= 0) {
                continue; //-- model predicts this; don't need default
            } else {
                value = inputData->getValue(i);
                (*missedValues) += value;
                pdv = Key::getKeyValue(inputData->getKey(i), keysize, varList, varList->getDV());
                if (pdv != defaultDV)
                    continue;

                //-- add this entry to maxpt; default rule applies
                if (value > 0) {
                    index = maxpt->indexOf(key, false);
                    maxpt->insertTuple(key, value, index);
                }
            }
        }
    }
    maxpt->sort();
    delete[] key;
    delete maxqt;
    delete dvt;
    return true;
}

int ManagerBase::getDefaultDVIndex() {
    if (!varList->isDirected())
        return NULL; // can only do this for directed models
    if (DVOrder == NULL)
        createDvOrder();
    return DVOrder[0];
}

int ManagerBase::getDvOrder(int index) {
    if (!varList->isDirected())
        return NULL;
    if (DVOrder == NULL)
        createDvOrder();
    int dv_card = varList->getVariable(varList->getDV())->cardinality;
    for (int i = 0; i < dv_card; ++i) {
        if (DVOrder[i] == index)
            return i;
    }
    return NULL;
}

static double *sort_freq;
static Variable *sort_dv_var;
int sortDV(const void *d1, const void *d2) {
    int a = *(int*) d1;
    int b = *(int*) d2;
    // Would prefer to use DBL_EPSILON here, but the frequencies we get for DV values (from the bottom reference)
    // are not precise enough for some reason.
    if (std::fabs(sort_freq[a] - sort_freq[b]) < 1e-10) {
        return strcmp(sort_dv_var->valmap[a], sort_dv_var->valmap[b]);
    }
    if (sort_freq[a] > sort_freq[b]) {
        return -1;
    }
    if (sort_freq[a] < sort_freq[b]) {
        return 1;
    }
    // Put this again, just in case.
    return strcmp(sort_dv_var->valmap[a], sort_dv_var->valmap[b]);
}

void ManagerBase::createDvOrder() {
    if (!varList->isDirected())
        return;
    if (DVOrder != NULL)
        return;
    sort_dv_var = varList->getVariable(varList->getDV());
    int dv_card = sort_dv_var->cardinality;
    DVOrder = new int[dv_card];
    // Build an array of frequencies, taken from the dependent relation (from the bottom reference)
    long long k;
    Table *depTable;
    for (k = 0; k < bottomRef->getRelationCount(); ++k) {
        if (!bottomRef->getRelation(k)->isIndependentOnly()) {
            depTable = bottomRef->getRelation(k)->getTable();
            break;
        }
    }
    sort_freq = new double[dv_card];
    for (k = 0; k < depTable->getTupleCount(); ++k) {
        sort_freq[Key::getKeyValue(depTable->getKey(k), keysize, varList, varList->getDV())] = depTable->getValue(k);
    }
    for (int i = 0; i < dv_card; ++i)
        DVOrder[i] = i;
    qsort(DVOrder, dv_card, sizeof(int), sortDV);
}

// Creates a product of the cardinalities of any variables missing from the model
// (but present in the data).  Used for adjusting calculated values when fitting
// a loopless model algorithmically.
double ManagerBase::getMissingCardinalityFactor(Model *model) {
    VariableList *vars = getVariableList();
    int vcount = vars->getVarCount();
    int rcount = model->getRelationCount();
    int vi, ri;
    int card;
    double missingCards = 1;
    for (vi = 0; vi < vcount; vi++) {
        card = vars->getVariable(vi)->cardinality;
        for (ri = 0; ri < rcount; ri++) {
            if (model->getRelation(ri)->findVariable(vi) >= 0) {
                card = 1;
                break;
            }
        }
        missingCards *= card;
    }
    return missingCards;
}

void ManagerBase::getPredictingVars(Model *model, int *varindices, int &varcount, bool includeDeps) {
    VariableList *vars = getVariableList();
    varcount = 0;
    for (int r = 0; r < model->getRelationCount(); r++) {
        Relation *rel = model->getRelation(r);
        if (rel->isIndependentOnly())
            continue;
        for (int iv = 0; iv < rel->getVariableCount(); iv++) {
            int varid = rel->getVariable(iv);
            if (vars->getVariable(varid)->dv && !includeDeps)
                continue;
            for (int jv = 0; jv < varcount; jv++) {
                if (varid == varindices[jv]) {
                    varid = -1;
                    break;
                }
            }
            if (varid >= 0)
                varindices[varcount++] = varid;
        }
    }
}

void ManagerBase::getRelevantVars(Model *model, int *varindices, int &varcount, bool includeDeps) {
    VariableList *vars = getVariableList();
    varcount = 0;
    for (int r = 0; r < model->getRelationCount(); r++) {
        Relation *rel = model->getRelation(r);
        if (rel->getVariableCount() == 1) { continue; }
        for (int iv = 0; iv < rel->getVariableCount(); iv++) {
            int varid = rel->getVariable(iv);
            if (vars->getVariable(varid)->dv && !includeDeps)
                continue;
            for (int jv = 0; jv < varcount; jv++) {
                if (varid == varindices[jv]) {
                    varid = -1;
                    break;
                }
            }
            if (varid >= 0)
                varindices[varcount++] = varid;
        }
    }
}

Relation *ManagerBase::getIndRelation() {
    if (!getVariableList()->isDirected())
        return NULL; // can only do this for directed models
    for (int i = 0; i < bottomRef->getRelationCount(); i++) {
        Relation *indRel = bottomRef->getRelation(i);
        if (indRel->isIndependentOnly())
            return indRel; // this is the one.
    }
    return NULL;
}

Relation *ManagerBase::getDepRelation() {
    // This function takes advantage of the fact that the bottom model has only two relations;
    // one is the IV relation, the other is the DV.
    if (!getVariableList()->isDirected())
        return NULL; // can only do this for directed models
    for (int i = 0; i < bottomRef->getRelationCount(); i++) {
        Relation *dep_rel = bottomRef->getRelation(i);
        if (!dep_rel->isIndependentOnly())
            return dep_rel; // this is the one.
    }
    return NULL;
}

bool ManagerBase::makeProjections(Model *model) {
    //-- create projections for all relations in model
    int count = model->getRelationCount();
    for (int i = 0; i < count; i++) {
        if (!makeProjection(model->getRelation(i)))
            return false;
    }
    return true;
}

void ManagerBase::deleteTablesFromCache() {
    relCache->deleteTables();
}

bool ManagerBase::deleteModelFromCache(Model *model) {
    return modelCache->deleteModel(model);
}

//-- intersect two variable lists, producing a third. returns true if intersection
//-- is not empty, and returns the list and count of common variables
static bool intersect(Relation *rel1, Relation *rel2, int* &var, int &count) {
    int *var1, *var2;
    int count1, count2;
    count1 = rel1->getVariableCount();
    var1 = rel1->getVariables();
    count2 = rel2->getVariableCount();
    var2 = rel2->getVariables();

    var = NULL;
    count = 0;
    for (int i = 0; i < count1; i++) {
        for (int j = 0; j < count2; j++) {
            if (var1[i] == var2[j]) {
                if (var == NULL)
                    var = new int[count1]; //this is sure to be large enough
                var[count++] = var1[i];
            }
        }
    }
    return var != NULL;
}


/**
 * compute the orthogonal expansion of a projection. This means taking every tuple in the projection, and
 * apportioning it evenly across all the states which map into the substate of that projection.
 */
void ManagerBase::expandTuple(double tupleValue, KeySegment *key, int *missingVars, int missingCount,
        Table *outTable, int currentMissingVar) {
    if (missingCount == 0) {
        outTable->addTuple(key, tupleValue);
    } else {
        int var = missingVars[currentMissingVar++];
        //-- make a copy of the key, with the current variable replaced
        //-- by each legal value in turn.
        KeySegment *newKey = new KeySegment[keysize];
        int varvalue;
        int cardinality = getVariableList()->getVariable(var)->cardinality;
        for (varvalue = 0; varvalue < cardinality; varvalue++) {
            Key::copyKey(key, newKey, keysize);
            Key::setKeyValue(newKey, keysize, getVariableList(), var, varvalue);
            //-- If we have set all the values, then add this tuple. Otherwise recurse.
            if (currentMissingVar >= missingCount) {
                outTable->addTuple(newKey, tupleValue);
            } else {
                expandTuple(tupleValue, newKey, missingVars, missingCount, outTable, currentMissingVar);
            }
        }
        delete[] newKey;
    }
}

void ManagerBase::makeOrthoExpansion(Relation *rel, Table *outTable) {
    //-- get an array of the variable indices which don't occur in the relation.
    int varCount = rel->getVariableList()->getVarCount();
    int *missingVars = new int[varCount];
    int missingCount = rel->copyMissingVariables(missingVars, varCount);
    Table *relTable = rel->getTable();

    long long tupleCount = relTable->getTupleCount();
    outTable->reset(keysize);
    for (long long i = 0; i < tupleCount; i++) {
        KeySegment *key = new KeySegment[keysize];
        relTable->copyKey(i, key);
        double value = relTable->getValue(i);
        expandTuple(value, key, missingVars, missingCount, outTable, 0);
		delete[] key;
    }
    delete[] missingVars;
    outTable->sort();
    outTable->normalize();
}
void ManagerBase::makeSbExpansion(Relation *rel, Table *table) {
    int varCount = rel->getVariableCount();
    int *vars = new int[varCount];
    varCount = rel->copyVariables(vars, varCount);

    KeySegment *dont_care_key = new KeySegment[keysize];
    for (int k = 0; k < keysize; k++) {
        dont_care_key[k] = DONT_CARE;
    }
	expandTuple(0, dont_care_key, vars, varCount, table, 0);
    delete[] dont_care_key;
    delete[] vars;
    //table->sort();
    //table->normalize();
}
bool ManagerBase::hasLoops(Model *model) {
    bool loops;
    double dloops = model->getAttribute(ATTRIBUTE_LOOPS);
    if (dloops < 0) { // -1 = not set, 1 = true, 0 = false
        loops = ocHasLoops(model);
        model->setAttribute(ATTRIBUTE_LOOPS, loops ? 1 : 0);
    } else {
        loops = (dloops > 0);
    }
    return loops;
}

// For information purposes, tells us the direction of the search.
// 0 = up, 1 = down
void ManagerBase::setSearchDirection(Direction dir) {
    searchDirection = dir;
}

double ManagerBase::computeDF(Relation *rel) { // degrees of freedom
    double df = rel->getAttribute(ATTRIBUTE_DF);
    if (df < 0.0) { //-- not set yet
        df = ::ocDegreesOfFreedom(rel);
        rel->setAttribute(ATTRIBUTE_DF, df);
    }
    return df;
}

double ManagerBase::computeDfSb(Model *model) {
    double df = model->getAttribute(ATTRIBUTE_DF);
    if (df < 0.0) { //-- not set yet
        df = ::ocDegreesOfFreedomStateBased(model);
        model->setAttribute(ATTRIBUTE_DF, df);
    }
    return df;
}

double ManagerBase::computeDF(Model *model) {
    double df = model->getAttribute(ATTRIBUTE_DF);
    if (df < 0.0) { //-- not set yet
        if (model->isStateBased()) {
            df = computeDfSb(model);
        } else {
            calculateDfAndEntropy(model);
            df = model->getAttribute(ATTRIBUTE_DF);
        }
    }
    return df;
}

double ManagerBase::computeH(Relation *rel) // uncertainty
        {
    double h = rel->getAttribute(ATTRIBUTE_H);
    if (h < 0) { //-- not set yet
        Table *table = rel->getTable();
        if (table == NULL) {
            makeProjection(rel);
            table = rel->getTable();
        }
        h = ocEntropy(table);
        rel->setAttribute(ATTRIBUTE_H, h);
    }
    return h;
}

double ManagerBase::computeH(Model *model, HMethod method, int SB) {
    double h;
    bool loops;

    if (method == ALGEBRAIC)
        loops = false;
    else if (method == IPF)
        loops = true;
    else
        loops = hasLoops(model);

    //-- for models with loops, compute fitted H value.  There may be
    //-- an H value as well, but this is ignored for models with loops.
    if (loops) {
        h = model->getAttribute(ATTRIBUTE_FIT_H);
        if (h < 0) {
            makeFitTable(model);
            h = ocEntropy(fitTable1);
            model->setAttribute(ATTRIBUTE_FIT_H, h);
            model->setAttribute(ATTRIBUTE_H, h);
        }
    } else {
        h = model->getAttribute(ATTRIBUTE_ALG_H);
        if (h < 0) { //-- not set yet
            calculateDfAndEntropy(model);
            h = model->getAttribute(ATTRIBUTE_ALG_H);
        }
        model->setAttribute(ATTRIBUTE_H, h);
    }
    return h;
}

double ManagerBase::computeTransmission(Model *model, HMethod method, int SB) {
    //-- compute analytically. Krippendorf claims that you
    //-- can't do this for models with loops, but experimental
    //-- comparison indicates that loops don't matter in computing this.
    double t;

    t = model->getAttribute(ATTRIBUTE_ALG_T);
    if (t < 0) { //-- not set yet
        double h = 0;

        if (SB) {
            h = computeH(model, IPF, SB);
        } else {
            h = computeH(model);
        }
        t = h - inputH;
        model->setAttribute(ATTRIBUTE_ALG_T, t);
        model->setAttribute(ATTRIBUTE_T, t);
    }
    return t;
}

struct DFAndHProc: public ocIntersectProcessor {
        double df;
        double h;
        ManagerBase *manager;
        DFAndHProc(ManagerBase *mgr) {
            df = 0;
            h = 0;
            manager = mgr;
        }
        void process(bool sign, Relation *rel, int count) {
            if (rel) {
                df += (sign ? 1 : -1) * manager->computeDF(rel) * count;
                h += (sign ? 1 : -1) * manager->computeH(rel) * count;
            }
        }
};

void ManagerBase::calculateDfAndEntropy(Model *model) {
    if ((model->getAttribute(ATTRIBUTE_DF) < 0) || (model->getAttribute(ATTRIBUTE_ALG_H) < 0)) {
        DFAndHProc processor(this);
        if (intersectArray != NULL) {
            delete[] intersectArray;
            intersectCount = 0;
            intersectMax = model->getRelationCount();
            intersectArray = NULL;
        }
        doIntersectionProcessing(model, &processor);
        model->setAttribute(ATTRIBUTE_DF, processor.df);
        model->setAttribute(ATTRIBUTE_ALG_H, processor.h);
    }
}

void ManagerBase::doIntersectionProcessing(Model *model, ocIntersectProcessor *proc) {
    //-- allocate intersect storage; this grows later if needed
    if (intersectArray == NULL) {
        intersectMax = model->getRelationCount();
        intersectArray = new VarIntersect[intersectMax];
    }
    int count = model->getRelationCount();
    VariableList *varList = model->getRelation(0)->getVariableList();
    Relation *rel;
    int i, j, k;
    //-- go through the relations in the model and create VarIntersect entries
    for (i = 0; i < count; i++) {
        rel = model->getRelation(i);
        while (intersectCount >= intersectMax) {
            intersectArray = (VarIntersect*) growStorage(intersectArray, sizeof(VarIntersect)*intersectMax, 2);
            intersectMax *= 2;
        }
        VarIntersect *intersect = intersectArray + (intersectCount++);
        intersect->rel = rel;
        intersect->startIndex = i;
        intersect->sign = true;
        intersect->count = 1;
        proc->process(intersect->sign, intersect->rel, intersect->count);
    }
    int level0end = intersectCount;
    bool sign = true;
    bool match;

    //-- given the previous level of intersection terms, construct the next level from
    //-- all intersections among the previous level. When an intersection is found, we
    //-- need to check the new intersections. If there is a match, we update its
    //-- include count; if there is no match, we create a new one. This process
    //-- terminates when no new terms have been added.
    VarIntersect *ip, *jp, *newp;
    VarIntersect *currentArray, *nextArray;
    int currentCount, nextCount;
    int nextMax;
    int *newvars, newcount;
    currentArray = intersectArray;
    currentCount = intersectCount;
    while (currentCount > 0) {
        sign = !sign;
        nextArray = new VarIntersect[intersectMax];
        nextCount = 0;
        nextMax = intersectMax;
        for (i = 0; i < currentCount; i++) {
            for (j = currentArray[i].startIndex + 1; j < level0end; j++) {
                ip = currentArray + i;
                jp = intersectArray + j;
                if (intersect(ip->rel, jp->rel, newvars, newcount)) {
                    rel = getRelation(newvars, newcount, true);
                    proc->process(sign, rel, ip->count);
                    // only add the relation to the intersect array if it has any potential for overlap.
                    // (when j==(level0end-1), that relation can be part of no further overlaps)
                    if (j < (level0end - 1)) {
                        match = false;
                        for (k = 0; k < nextCount; k++) {
                            if ((nextArray[k].rel == rel) && (nextArray[k].startIndex == j)) {
                                match = true;
                                nextArray[k].count += ip->count;
                                break;
                            }
                        }
                        if (!match) {
                            while (nextCount >= nextMax) {
                                nextArray = (VarIntersect*) growStorage(nextArray, sizeof(VarIntersect)*nextMax, 2);
                                nextMax *= 2;
                            }
                            newp = nextArray + (nextCount++);
                            newp->rel = rel;
                            newp->startIndex = j;
                            newp->sign = sign;
                            newp->count = ip->count;
                        }
                    }
                    delete[] newvars;
                }
            }
        }
        if (currentArray != intersectArray) {
            delete[] currentArray;
        }
        currentArray = nextArray;
        nextArray = NULL;
        currentCount = nextCount;
    }
    if (currentArray != intersectArray) {
        delete[] currentArray;
    }
}

// !!! This function computes dependent stats whether or not this is a directed system. !!!
// Perhaps this should be fixed. [jsf]
void ManagerBase::computeStatistics(Relation *rel) {
    int varcount;
    int maxVars = rel->getVariableCount();
    int *varindices = new int[maxVars];
    int tupleCount = inputData->getTupleCount();

    //-- Get a pointer to the independent-only relation
    varcount = rel->getIndependentVariables(varindices, maxVars);
    Relation *indRel = getRelation(varindices, varcount, true);

    //-- now the dependent-only
    varcount = rel->getDependentVariables(varindices, maxVars);
    Relation *depRel = getRelation(varindices, varcount, true);
    //-- get the various uncertainties and compute basic combinations
    double h = computeH(rel);
    double hDep = computeH(depRel);
    double hInd = computeH(indRel);
    double hCond = h - hInd;
    rel->setAttribute(ATTRIBUTE_COND_H, hCond);
    rel->setAttribute(ATTRIBUTE_COND_DH, hDep != 0.0 ? (hDep - h) / hDep : 0.0);
    rel->setAttribute(ATTRIBUTE_COND_PCT_DH, hInd != 0.0 ? 100 * (hDep - h) / hInd : 0.0);
    rel->setAttribute(ATTRIBUTE_IND_H, hInd);
    rel->setAttribute(ATTRIBUTE_DEP_H, hDep);

    //-- get the NC (cartesian product) measures
    //double hc = (double)rel->getNC();
    long long depNC = depRel->getNC();
    long long indNC = indRel->getNC();

    //-- get the df measures.
    long long df = (depNC - 1) * indNC;
    long long ddf = depNC * indNC - (depNC + indNC) - 1;
    double totalLR = ocLR(tupleCount, depNC * indNC, h);
    double indLR = ocLR(tupleCount, indNC, hInd);
    double condLR = totalLR - indLR;
    rel->setAttribute(ATTRIBUTE_COND_DF, df);
    rel->setAttribute(ATTRIBUTE_COND_DDF, ddf);
    rel->setAttribute(ATTRIBUTE_TOTAL_LR, totalLR);
    rel->setAttribute(ATTRIBUTE_IND_LR, indLR);
    rel->setAttribute(ATTRIBUTE_COND_LR, condLR);

    double l2 = 2.0 * M_LN2 * tupleCount * (hDep - hCond);
    double hCondProb = chic(condLR, df);
    rel->setAttribute(ATTRIBUTE_COND_H_PROB, hCondProb);
    delete[] varindices;
}

void ManagerBase::computeRelWidth(Model *model) {
    //-- relation widths are the min and max number of variables among the relations
    //-- in the model. For directed systems the all-independent relation is not included
    //-- in this. These values are used primarily for filtering and sorting models
    if (model->getAttribute(ATTRIBUTE_MAX_REL_WIDTH) > 0)
        return; // already did this
    long minwidth = 0, maxwidth = 0;
    bool directed = getVariableList()->isDirected();
    long i, relCount = model->getRelationCount();
    for (i = 0; i < relCount; i++) {
        Relation *rel = model->getRelation(i);
        if (directed && rel->isIndependentOnly())
            continue; // skip all-ind relation
        int width = rel->getVariableCount();
        if (maxwidth == 0) { // first time
            minwidth = maxwidth = width;
        } else {
            minwidth = minwidth < width ? minwidth : width;
            maxwidth = maxwidth > width ? maxwidth : width;
        }
    }
    model->setAttribute(ATTRIBUTE_MIN_REL_WIDTH, (double) minwidth);
    model->setAttribute(ATTRIBUTE_MAX_REL_WIDTH, (double) maxwidth);
}

double ManagerBase::computeLR(Model *model) {
    double lr = model->getAttribute(ATTRIBUTE_LR);
    if (lr < 0) {
        lr = std::fabs(2.0 * M_LN2 * sampleSize * (computeTransmission(model) - computeTransmission(refModel)));
        model->setAttribute(ATTRIBUTE_LR, lr);
    }
    return lr;
}

double ManagerBase::computeDDF(Model *model) {
    // This is not an accurate method of computing DDF, in many cases.
    // The VB & SB managers do a better job of it.
    double ddf = model->getAttribute(ATTRIBUTE_DDF);
    if (ddf >= 0)
        return ddf;
    if (model == refModel) {
        model->setAttribute(ATTRIBUTE_DDF, 0);
        return 0;
    }
    model->setAttribute(ATTRIBUTE_DDF, ddf);
    return ddf;
}

void ManagerBase::computeIncrementalAlpha(Model *model) {
    if (model == NULL)
        return;
    double incr_alpha = model->getAttribute(ATTRIBUTE_INCR_ALPHA);
    if (incr_alpha < 0) {
        double refL2 = computeLR(model);
        double refDDF = computeDDF(model);
        double prog_id;
        double ia_reachable; // To test if all steps to a model have had incr_alpha < 0.05
        Model *progen = model->getProgenitor();
        if (progen == NULL) {
            prog_id = 0;
            incr_alpha = 0;
            ia_reachable = 1;
        } else {
            prog_id = (double) progen->getID();
            double prog_ddf = computeDDF(progen);
            double prog_lr = computeLR(progen);
            incr_alpha = csa(std::fabs(prog_lr - refL2), std::fabs(prog_ddf - refDDF));
            if ((incr_alpha < alpha_threshold) && (progen->getAttribute(ATTRIBUTE_INCR_ALPHA_REACHABLE) == 1)) {
                ia_reachable = 1;
            } else {
                ia_reachable = 0;
            }
        }
        model->setAttribute(ATTRIBUTE_INCR_ALPHA, incr_alpha);
        model->setAttribute(ATTRIBUTE_PROG_ID, prog_id);
        model->setAttribute(ATTRIBUTE_INCR_ALPHA_REACHABLE, ia_reachable);
    }
}

void ManagerBase::compareProgenitors(Model *model, Model *newProgen) {
    if ((model == NULL) || (newProgen == NULL))
        return;
    Model *oldProgen = model->getProgenitor();
    if (oldProgen == NULL) {
        model->setProgenitor(newProgen);
        return;
    }
    // compute and save old IA, then new IA
    computeIncrementalAlpha(model);
    double old_IA = model->getAttribute(ATTRIBUTE_INCR_ALPHA);
    double old_IA_reach = model->getAttribute(ATTRIBUTE_INCR_ALPHA_REACHABLE);

    model->setProgenitor(newProgen);
    model->setAttribute(ATTRIBUTE_INCR_ALPHA, -1);
    model->setAttribute(ATTRIBUTE_PROG_ID, -1);
    model->setAttribute(ATTRIBUTE_INCR_ALPHA_REACHABLE, -1);
    computeIncrementalAlpha(model);
    double new_IA = model->getAttribute(ATTRIBUTE_INCR_ALPHA);
    double new_IA_reach = model->getAttribute(ATTRIBUTE_INCR_ALPHA_REACHABLE);

    // The new progen is now in place. If it's better than (or good as) the old, keep it and return.
    // Otherwise, put the old one back.
    // searchDirection: 0=up, 1=down.  When searching up, prefer small incr.alpha;  when down, large.
    // Also, when searching up, we first prefer models that are reachable, i.e., every step has IA <= 0.05.
    // If the reference is the top (or is a custom start model above these ones), then prefer large alpha.
    if ((refModel == topRef) || ((refModel != bottomRef) && (searchDirection == Direction::Descending))) {
        if (old_IA <= new_IA)
            return;
    } else {
        if ((old_IA >= new_IA) && (old_IA_reach == new_IA_reach))
            return;
        if ((old_IA_reach != 1) && (new_IA_reach == 1))
            return;
    }
    model->setProgenitor(oldProgen);
    model->setAttribute(ATTRIBUTE_INCR_ALPHA, -1);
    model->setAttribute(ATTRIBUTE_PROG_ID, -1);
    model->setAttribute(ATTRIBUTE_INCR_ALPHA_REACHABLE, -1);
    computeIncrementalAlpha(model);
}

void ManagerBase::setValuesAreFunctions(int flag) {
    if (flag == 0)
        valuesAreFunctions = false;
    else {
        valuesAreFunctions = true;
        ocOptionDef *optDef = options->findOptionByName("function-values");
        if (optDef)
            setOptionString(optDef, "Y");
    }
}

Model *ManagerBase::makeModel(const char *name, bool makeProject) {
    const char *cp = name, *cp2, *cp3;
    // Count how many relations are in the name, for initializing the Model object.
    int relCount = 0;
    while (cp != NULL) {
        cp = strchr(cp, ':');
        relCount++;
        if (cp != NULL)
            cp++;
    }
    cp = name;
    Model *model = new Model(relCount);
    char *relname = new char[(1 + varList->getMaxAbbrevLen()) * varList->getVarCount()];
    int varcount, notCount;
    int *vars = new int[varList->getVarCount()];
    bool atStart = true;
    int i, j;
    bool varFound;
    Relation *rel;
    while (cp) {
        cp2 = strchr(cp, ':');
        if (cp2 != NULL) {
            int len = cp2 - cp;
            strncpy(relname, cp, len);
            relname[len] = '\0';
            cp = cp2 + 1;
        } else {
            strcpy(relname, cp);
            cp = NULL;
        }
        // if relname is "IV", is at the start of the string, and this is directed
        // replace "IV" with the abbrevs of all the IVs
        if (varList->isDirected() && (atStart == true) && (strcmp(relname, "IV") == 0)) {
            rel = getChildRelation(getTopRefModel()->getRelation(0), varList->getDV());
        // if relname is "IVI" at the start of a neutral model, add all single-variable relations
        } else if (!varList->isDirected() && (atStart == true) && (strcmp(relname, "IVI") == 0)) {
            for (i=0; i < varList->getVarCount(); i++) {
                vars[0] = i;
                rel = getRelation(vars, 1, makeProject);
                model->addRelation(rel, true);
            }
            atStart = false;
            continue;
        } else if (strchr(relname, '[') != NULL) {
            cp2 = strchr(relname, '[');
            cp2++;
            cp3 = strchr(cp2, ']');
            if (cp3 == NULL) {
                delete model;
                delete relname;
                delete vars;
                return NULL; // error in name
            }
            relname[cp3 - relname] = '\0';
            int *notVars = new int[varList->getVarCount()];
            notCount = varList->getVariableList(cp2, notVars);
            varcount = 0;
            // Now add in every variable in the full varList that is not in the notVars list.
            for (i = 0; i < varList->getVarCount(); i++) {
                varFound = false;
                for (j = 0; j < notCount; j++) {
                    if (notVars[j] == i) {
                        varFound = true;
                        break;
                    }
                }
                if (!varFound) {
                    vars[varcount] = i;
                    varcount++;
                }
            }
            delete notVars;
            if (varcount == 0) {
                delete model;
                delete relname;
                delete vars;
                return NULL; // error in name
            }
            rel = getRelation(vars, varcount, makeProject);
        } else {
            varcount = varList->getVariableList(relname, vars);
            if (varcount == 0) {
                delete model;
                delete relname;
                delete vars;
                return NULL; // error in name
            }
            rel = getRelation(vars, varcount, makeProject);
        }
        if (rel == NULL) {
            delete model;
            delete relname;
            delete vars;
            return NULL; // error in name
        }
        model->addRelation(rel, true);
        atStart = false;
    }
    delete[] vars;
    delete[] relname;

    //-- put it in the cache; return the cached one if present
    if (!modelCache->addModel(model)) {
        //-- already exists in cache; return that one
        Model *cachedModel = modelCache->findModel(model->getPrintName());
        delete model;
        model = cachedModel;
    }
    return model;
}

#define MAXSTATENAME 10
Model *ManagerBase::makeSbModel(const char *name, bool makeProject) {
    const char *cp = name, *cp2;
    // Count how many relations are in the name, for initializing the Model object.
    int relCount = 0;
    while (cp != NULL) {
        cp = strchr(cp, ':');
        relCount++;
        if (cp != NULL)
            cp++;
    }
    cp = name;
    Model *model = new Model(relCount);
    // This estimate for maximum relation name length is questionable [jsf]
    char *relName = new char[(1 + varList->getMaxAbbrevLen()) * varList->getVarCount() * 2 * MAXSTATENAME];
    int varCount;
    int *vars = new int[varList->getVarCount()];
    int *states = new int[varList->getVarCount()];
    bool atStart = true;
    Relation *rel;
    while (cp) {
        cp2 = strchr(cp, ':');
        if (cp2 != NULL) {
            int len = cp2 - cp;
            strncpy(relName, cp, len);
            relName[len] = '\0';
            cp = cp2 + 1;
        } else {
            strcpy(relName, cp);
            cp = NULL;
        }
        // if relname is "IV", is at the start of the string, and this is directed,
        // replace "IV" with the abbreviations of all the IVs
        if (varList->isDirected() && (atStart == true) && (strcmp(relName, "IV") == 0)) {
            const char *indName = getIndRelation()->getPrintName();
            varCount = varList->getVarStateList(indName, vars, states);
            if (varCount == 0) {
                delete model, relName, vars;
                return NULL; // error in name
            }
            rel = getRelation(vars, varCount, makeProject, states);
        } else {
            varCount = varList->getVarStateList(relName, vars, states);
            if (varCount == 0) {
                delete model, relName, vars;
                return NULL; // error in name
            }
            rel = getRelation(vars, varCount, makeProject, states);
        }
        if (rel == NULL) {
            delete model, relName, vars;
            return NULL; // error in name
        }
        model->addRelation(rel, true, getModelCache());
        atStart = false;
    }
    model->completeSbModel();

    //-- put it in the cache; return the cached one if present
    if (!modelCache->addModel(model)) {
        //-- already exists in cache; return that one
        Model *cachedModel = modelCache->findModel(model->getPrintName());
        delete model;
        model = cachedModel;
    }
    delete[] vars;
    delete[] states;
    delete[] relName;
    return model;
}

void ManagerBase::printOptions(bool printHTML, bool skipNominal) {
    options->write(NULL, printHTML, skipNominal);
    if (printHTML) {
        printf("<tr><td>Alpha threshold</td><td>%.3g</td></tr>\n", alpha_threshold);
        printf("<tr><td>Data Lines Read</td><td>%d</td></tr>\n", dataLines);
    } else {
        printf("Data Lines Read\t%d\n", dataLines);
        printf("Alpha threshold\t%.3g\n", alpha_threshold);
    }
}

void ManagerBase::printSizes() {
    long size;
    size = relCache->size();
    printf("Rel-cache: %ld; ", size);
    size = modelCache->size();
    printf("Model cache: %ld; ", size);
    //	relCache->dump();
    modelCache->dump();
}

void ManagerBase::dumpRelations() {
    relCache->dump();
}

void ManagerBase::fitTestAlgebraic(Model* model, Table* algTable, double missingCard, const FitIntersectMap& fitIs) {
    long long inSize = testData->getTupleCount();

    // for every tuple in test:
    for (long long ti = 0; ti < inSize; ti++) {
        KeySegment* tupleKey = testData->getKey(ti);
        
        // if this tuple wasn't in inputData:
        if (inputData->indexOf(tupleKey) == -1) {
            double outValue = 1;
            
            // for each item in intersectArray
            for (auto it=fitIs.begin(); it != fitIs.end(); ++it) {
                // get value from relation for masked key
                double value = it->first->getMatchingTupleValue(tupleKey);

                // if value is ever zero:
                // set outValue to zero and end for-loop
                if (std::fabs(value) < DBL_EPSILON) {
                    outValue = 0;
                    break;
                }

                double vp = std::pow(value, it->second);
                // mult/div value into outValue
                outValue *= vp;
            }
            // put outvalue into fitted table
            algTable->sumTuple(tupleKey, outValue / missingCard);
        }
    }
}

bool ManagerBase::makeFitTableAlgebraic(Model* model) {
    FitIntersectMap fitIs = computeIntersectLevels(model);

    for (auto it=fitIs.begin(); it != fitIs.end(); ++it) {
        makeProjection(it->first);
    }

    double missingCard = getMissingCardinalityFactor(model);
    
    long long inSize = inputData->getTupleCount();
    Table *algTable = new Table(keysize, inSize);

    // for every tuple in training data:
    for (long long ti = 0; ti < inSize; ti++) {
        KeySegment* tupleKey = inputData->getKey(ti);
       
        double outValue = 1;    
        // for each item in fitIntersectArray:
        for (auto it=fitIs.begin(); it != fitIs.end(); ++it) {
            
            double v = it->first->getMatchingTupleValue(tupleKey);
            
            if (v <= DBL_EPSILON) {
                outValue = 0;
                break;
            }
            double vp = std::pow(v, it->second); 
            outValue *= vp;
        } 
    
        algTable->sumTuple(tupleKey, outValue / missingCard);
    } 

    if (testData) { fitTestAlgebraic(model, algTable, missingCard, fitIs); }

    algTable->sort();
    if (fitTable1) delete fitTable1;
    fitTable1 = algTable;
 
    return true;
}

#include <vector>
#include <algorithm>

// The projected fit can be switched off, to compare a build with itself:
// ManagerBase::setProjectedFit(false), or the environment variable OCCAM_FULL_IPF set before the program starts.
static bool projectedFitOn = true;
void ManagerBase::setProjectedFit(bool on) { projectedFitOn = on; }
bool ManagerBase::getProjectedFit() {
    static const bool envOff = (getenv("OCCAM_FULL_IPF") != NULL);
    return projectedFitOn && !envOff;
}

/*
 * makeFitTableProjected - the fit of a directed variable-based model, without iterating over the full table.
 *
 * The model has the relation IV (all independent variables) and other relations.  Let U be the independent
 * variables that occur in the other relations and Z the dependent variable.  makeFitTableIPF() starts from
 * the expansion of IV, q(iv,z) = p(iv)/|Z|, and after every pass over a relation the table still has the form
 *      q(iv,z) = p(iv) / p(u) * r(u,z)          u = the U state of iv,  r = the projection of q onto U and Z
 * A pass over a relation other than IV multiplies r(u,z) by (relation's data value / projection of r); a pass
 * over IV multiplies r(u,z) by p(u) / sum_z r(u,z).  So the iteration can be run on r, which has one cell per
 * observed U state and DV state, and the full table is written once at the end.  The largest deviation of
 * the IV pass, max |p(iv) - sum_z q(iv,z)|, is (largest p(iv) within u) * |1 - sum_z r(u,z) / p(u)|, so the
 * stopping rule is the same too.
 *
 * makeFitTableIPF() drops a tuple whose value falls to DBL_EPSILON or below.  Here a cell is dropped only when
 * its relation value or its projection is that small (the same test); if a value ever comes near that limit
 * for another reason, this function gives up and returns false, and the full-table code does the fit.
 */
bool ManagerBase::makeFitTableProjected(Model *model, Relation **rels, int relCount, int ivIndex, double delta2,
        double maxiter) {
    const double NEAR_ZERO = 1e-13;
    if (!getProjectedFit()) return false;
    if (!varList->isDirected() || model->isStateBased()) return false;
    const int ks = keysize;
    const int nvars = varList->getVarCount();
    const int dv = varList->getDV();
    Relation *ivRel = rels[ivIndex];
    if (ivRel->isStateBased() || !ivRel->isIndependentOnly() || ivRel->getVariableCount() != nvars - 1) return false;
    Table *ivTable = ivRel->getTable();
    if (ivTable == NULL) return false;
    const long long nIV = ivTable->getTupleCount();
    const int cardZ = varList->getVariable(dv)->cardinality;
    if (nIV <= 0 || cardZ <= 0) return false;

    //-- U: the independent variables that occur in the other relations
    std::vector<char> inU(nvars, 0);
    bool hasDV = false;
    for (int r = 0; r < relCount; r++) {
        if (r == ivIndex) continue;
        Relation *rel = rels[r];
        if (rel->isStateBased() || rel->getTable() == NULL) return false;
        int *v = rel->getVariables();
        int vc = rel->getVariableCount();
        for (int i = 0; i < vc; i++) {
            if (v[i] == dv) hasDV = true;
            else inU[v[i]] = 1;
        }
    }
    if (!hasDV) return false;
    std::vector<int> uvars;
    for (int i = 0; i < nvars; i++)
        if (inU[i]) uvars.push_back(i);
    std::vector<KeySegment> umask(ks);
    Key::buildMask(umask.data(), ks, varList, uvars.data(), (int) uvars.size());

    //-- the U state of every IV state: sort the IV tuples by their key masked to U
    std::vector<KeySegment> mk((size_t) nIV * ks);
    for (long long i = 0; i < nIV; i++) {
        KeySegment *k = ivTable->getKey(i);
        for (int s = 0; s < ks; s++) mk[(size_t) i * ks + s] = k[s] | umask[s];
    }
    std::vector<long long> order(nIV);
    for (long long i = 0; i < nIV; i++) order[i] = i;
    KeySegment *mkp = mk.data();
    std::sort(order.begin(), order.end(), [mkp, ks](long long a, long long b) {
        int c = Key::compareKeys(mkp + a * ks, mkp + b * ks, ks);
        return c < 0 || (c == 0 && a < b);
    });
    std::vector<long long> iv2u(nIV);
    std::vector<long long> urep;            // one IV tuple of each U state, for its key
    for (long long n = 0; n < nIV; n++) {
        long long i = order[n];
        if (n == 0 || Key::compareKeys(mkp + order[n - 1] * ks, mkp + i * ks, ks) != 0) urep.push_back(i);
        iv2u[i] = (long long) urep.size() - 1;
    }
    const long long nU = (long long) urep.size();
    std::vector<double> pu(nU, 0.0), maxp(nU, 0.0), minp(nU, 2.0);
    double denom = 0.0;
    for (long long i = 0; i < nIV; i++) {
        double p = ivTable->getValue(i);
        if (!(p > NEAR_ZERO)) return false;
        long long u = iv2u[i];
        pu[u] += p;
        if (p > maxp[u]) maxp[u] = p;
        if (p < minp[u]) minp[u] = p;
        denom += p;
    }
    denom *= cardZ;                         // the expansion of IV has |Z| tuples of value p(iv) per IV state

    //-- r: one cell per U state and DV state; 0 = dropped
    const size_t nCells = (size_t) nU * cardZ;
    std::vector<double> rv(nCells);
    for (long long u = 0; u < nU; u++)
        for (int z = 0; z < cardZ; z++) rv[(size_t) u * cardZ + z] = pu[u] / denom;

    //-- where each cell falls in the data table of each of the other relations (-1 = not there)
    std::vector<std::vector<long long> > cell(relCount);
    std::vector<std::vector<double> > proj(relCount);
    std::vector<KeySegment> key(ks);
    for (int r = 0; r < relCount; r++) {
        if (r == ivIndex) continue;
        Table *t = rels[r]->getTable();
        KeySegment *mask = rels[r]->getMask();
        cell[r].resize(nCells);
        proj[r].resize((size_t) t->getTupleCount());
        for (long long u = 0; u < nU; u++) {
            for (int z = 0; z < cardZ; z++) {
                for (int s = 0; s < ks; s++) key[s] = mkp[urep[u] * ks + s];
                Key::setKeyValue(key.data(), ks, varList, dv, z);
                for (int s = 0; s < ks; s++) key[s] |= mask[s];
                cell[r][(size_t) u * cardZ + z] = t->indexOf(key.data());
            }
        }
    }

    //-- the iteration of makeFitTableIPF(), on r
    int iter;
    double error = 0.0;
    for (iter = 0; iter < maxiter; iter++) {
        error = 0.0;
        for (int r = 0; r < relCount; r++) {
            if (r == ivIndex) {
                for (long long u = 0; u < nU; u++) {
                    double *c = &rv[(size_t) u * cardZ];
                    double sum = 0.0;
                    bool any = false;
                    for (int z = 0; z < cardZ; z++) {
                        if (c[z] > 0.0) { sum += c[z]; any = true; }
                    }
                    if (!any) continue;
                    double ratio = sum / pu[u];                 // projection of q onto an IV state = p(iv) * ratio
                    if (!(minp[u] * ratio > NEAR_ZERO)) return false;
                    error = fmax(error, maxp[u] * std::fabs(1.0 - ratio));
                    for (int z = 0; z < cardZ; z++) {
                        if (c[z] > 0.0) {
                            c[z] = c[z] * pu[u] / sum;
                            if (!(c[z] * minp[u] / pu[u] > NEAR_ZERO)) return false;
                        }
                    }
                }
            } else {
                Table *t = rels[r]->getTable();
                std::vector<long long> &cl = cell[r];
                std::vector<double> &pr = proj[r];
                std::fill(pr.begin(), pr.end(), 0.0);
                for (size_t n = 0; n < nCells; n++) {
                    if (rv[n] > 0.0 && cl[n] >= 0) pr[(size_t) cl[n]] += rv[n];
                }
                for (size_t n = 0; n < nCells; n++) {
                    if (!(rv[n] > 0.0)) continue;
                    double newValue = 0.0;
                    long long j = cl[n];
                    if (j >= 0) {
                        double relValue = t->getValue(j);
                        if (relValue > DBL_EPSILON) {
                            double projValue = pr[(size_t) j];
                            if (projValue > DBL_EPSILON) {
                                newValue = rv[n] * relValue / projValue;
                            }
                            error = fmax(error, std::fabs(relValue - projValue));
                        }
                    }
                    if (newValue > 0.0) {
                        long long u = (long long) (n / cardZ);
                        if (!(newValue * minp[u] / pu[u] > NEAR_ZERO)) return false;
                    }
                    rv[n] = newValue;
                }
            }
        }
        if (error < delta2) // check convergence
            break;
    }

    //-- write the full table: q(iv,z) = p(iv) / p(u) * r(u,z)
    fitTable1->reset(ks);
    for (long long i = 0; i < nIV; i++) {
        long long u = iv2u[i];
        double f = ivTable->getValue(i) / pu[u];
        ivTable->copyKey(i, key.data());
        for (int z = 0; z < cardZ; z++) {
            double v = rv[(size_t) u * cardZ + z];
            if (v > 0.0) {
                Key::setKeyValue(key.data(), ks, varList, dv, z);
                fitTable1->addTuple(key.data(), f * v);
            }
        }
    }
    fitTable1->sort();
    model->setAttribute(ATTRIBUTE_IPF_ITERATIONS, (double) iter);
    model->setAttribute(ATTRIBUTE_IPF_ERROR, error);
    return true;
}

bool ManagerBase::makeFitTableIPF(Model* model) {
    // For looped & SB models, proceed to solve with IPF.
    stateSpaceSize = (unsigned long long) ocDegreesOfFreedom(varList) + 1;
    if (!fitTable1) {
        //-- for large state spaces, start with less space and let it grow.
        if (stateSpaceSize > 1000000)
            stateSpaceSize = 1000000;
        fitTable1 = new Table(keysize, stateSpaceSize);
    }
    fitTable1->reset(keysize);
    KeySegment *key = new KeySegment[keysize];
    int k;
    double error = 0;

    makeProjections(model);
    int relCount = model->getRelationCount();
	Relation **rels = new Relation*[relCount];
	Table **tables = new Table*[relCount];
	KeySegment **segments = new KeySegment*[relCount];    for (int r = 0; r < relCount; r++) {
        rels[r] = model->getRelation(r);
        tables[r] = model->getRelation(r)->getTable();
        segments[r] = model->getRelation(r)->getMask();
    }

    // compute the number of nonzero tuples in the expansion of each relation, and start
    // with the one where this is smallest (to minimize memory usage)
    int startRel = 0;
    double expsize = rels[0]->getExpansionSize();
    double newexpsize;
    for (int r = 1; r < relCount; r++) {
        newexpsize = rels[r]->getExpansionSize();
        if (newexpsize < expsize) {
            startRel = r;
            expsize = newexpsize;
        }
    }
    // configurable fitting parameters:  convergence error. This is approximately in units of samples.
    // if initial data was probabilities, an artificial scale of 1000 is used.
    double delta2;
    getOptionFloat("ipf-maxdev", NULL, &delta2);
    if (this->sampleSize > 0) {
        delta2 /= sampleSize;
    } else {
        delta2 /= 1000;
    }
    double maxiter = 1;
    if (hasLoops(model) || (model->isStateBased() && (model->getRelationCount() > 1))) {
        getOptionFloat("ipf-maxit", NULL, &maxiter);
    }

    // Directed variable-based models: iterate on the projection onto the model's own variables.
    if (makeFitTableProjected(model, rels, relCount, startRel, delta2, maxiter)) {
        delete[] key;
        delete[] rels;
        delete[] tables;
        delete[] segments;
        return true;
    }

    // Everything else: iterate over the full table, as before.
    if (!fitTable2) {
        if (stateSpaceSize > 1000000)
            stateSpaceSize = 1000000;
        fitTable2 = new Table(keysize, stateSpaceSize);
    }
    if (!projTable) {
        if (stateSpaceSize > 1000000)
            stateSpaceSize = 1000000;
        projTable = new Table(keysize, stateSpaceSize);
    }
    fitTable1->reset(keysize);
    fitTable2->reset(keysize);
    projTable->reset(keysize);
    makeOrthoExpansion(rels[startRel], fitTable1);

    int iter, r;
    long long i, j;
    long long tupleCount;
    double newValue, value, relValue, projValue;
    Relation *rel;
    Table *table;
    KeySegment *mask;
    for (iter = 0; iter < maxiter; iter++) {
        error = 0.0; // absolute difference between original projection and computed values
        for (r = 0; r < relCount; r++) {
            rel = rels[r];
            table = tables[r];
            mask = segments[r];
            // create a projection of the computed data, based on the variables in the relation
            projTable->reset(keysize);
            makeProjection(fitTable1, projTable, rel);
            // for each tuple in fitTable1, create a scaled tuple in fitTable2, scaled by the
            // ratio of the projection from the input data, and the computed projection
            // from the previous iteration.  In any cases where the input marginal is
            // zero, or where the computed marginal is zero, skip this tuple (equivalent
            // to setting it to zero, but conserves space).
            tupleCount = fitTable1->getTupleCount();
            fitTable2->reset(keysize);
            for (i = 0; i < tupleCount; i++) {
                newValue = 0.0;
                fitTable1->copyKey(i, key);
                value = fitTable1->getValue(i);
                for (k = 0; k < keysize; k++)
                    key[k] |= mask[k];
                j = table->indexOf(key);
                if (j >= 0) {
                    relValue = table->getValue(j);
                    if (relValue > DBL_EPSILON) {
                        j = projTable->indexOf(key);
                        if (j >= 0) {
                            projValue = projTable->getValue(j);
                            if (projValue > DBL_EPSILON) {
                                newValue = value * relValue / projValue;
                            }
                            error = fmax(error, std::fabs(relValue - projValue));
                        } else {
                            error = fmax(error, relValue);
                        }
                    }
                }
                if (newValue > DBL_EPSILON) {
                    fitTable1->copyKey(i, key);
                    fitTable2->addTuple(key, newValue);
                }
            }
            Table *ftswap = fitTable1;        // swap fitTable1 and fitTable2 for next pass
            fitTable1 = fitTable2;
            fitTable2 = ftswap;
        }
        if (error < delta2)         // check convergence
            break;
    }
    fitTable1->sort();
    model->setAttribute(ATTRIBUTE_IPF_ITERATIONS, (double) iter);
    model->setAttribute(ATTRIBUTE_IPF_ERROR, error);
    delete[] key;
	delete[] rels;
	delete[] tables;
	delete[] segments;
    return true;
}

bool ManagerBase::makeFitTable(Model *model) {
    
    if (model == nullptr) { return false; }
    
    // Check for models that can be fit algorithmically. 
    // If so, solve that way.

    else if (!hasLoops(model) 
          && !model->isStateBased() 
          && !getVariableList()->isDirected()) 
        { return makeFitTableAlgebraic(model); }
    else 
        { return makeFitTableIPF(model); }
}

FitIntersectMap ManagerBase::computeIntersectLevels(Model* model) {

    // Allocate new workspace array
    int fitIntersectCount = 0;
    long fitIntersectMax = model->getRelationCount();
    VarIntersect *fitIntersectArray = new VarIntersect[fitIntersectMax];


    // Initialize the VarIntersects in the work array. 
    for (int i = 0; i < fitIntersectMax; i++) {
        Relation* rel = model->getRelation(i);
        VarIntersect *intersect = fitIntersectArray + (fitIntersectCount++);
        intersect->rel = rel;
        intersect->startIndex = i;
        intersect->sign = true;
    }

    // Do all of the work of figuring out the intersects.
    // Then we'll do a pass over the work array to
    // represent the intersects in a more compressed way.
    // Much of the work in the below section can probably be elided.
    int levelstart = 0;
    int levelend = fitIntersectCount;
    int level0end = fitIntersectCount;
    bool sign = true;
    int *newvars, newcount;

    while (levelend > levelstart) {
        sign = !sign;
        for (int i = levelstart; i < levelend; i++) {
            for (int j = fitIntersectArray[i].startIndex + 1; j < level0end; j++) {
                VarIntersect* ip = fitIntersectArray + i;
                VarIntersect* jp = fitIntersectArray + j;

                if (intersect(ip->rel, jp->rel, newvars, newcount)) {

                    Relation* rel = getRelation(newvars, newcount, true);
                    //-- add this intersection term to the DF, and append to list
                    while (fitIntersectCount >= fitIntersectMax) {
                        fitIntersectArray =
                                (VarIntersect*) growStorage(fitIntersectArray, sizeof(VarIntersect)*fitIntersectMax, 2);
                        fitIntersectMax *= 2;
                    }
                    VarIntersect* newp = fitIntersectArray + (fitIntersectCount++);
                    newp->rel = rel;
                    newp->startIndex = j;
                    newp->sign = sign;
                    delete[] newvars;
                }
            }
        }
        levelstart = levelend;
        levelend = fitIntersectCount;
    }

    // Allocate the map of intersect levels,
    //  which is what is actually of interest
    FitIntersectMap out;
    // Iterate over the work array and add everything to the map.
    for(long long ri = 0; ri < fitIntersectCount; ++ri) {
        VarIntersect fi = fitIntersectArray[ri];
    
        // NOTE: C++ std::map has the following behavior for operator[]:
        // when the key does not yet exist, a new element is inserted using the default constructor -- 0, in the case of `long long`.
        out[fi.rel] += fi.sign ? 1 : -1;
    }

    delete[] fitIntersectArray;
    return out;
}


Table* ManagerBase::disownTable() {
    Table* ret = fitTable1;
    fitTable1 = nullptr;
    return ret;
}

Table* ManagerBase::getIndepTable() {
    Table* oldFitTable1 = disownTable();

    makeFitTable(bottomRef);
    Table* table = fitTable1;

    fitTable1 = oldFitTable1;
    return table;}



// For example:
// To get an independence model for a relation AB:
//   call with projectTo = that relation; fitModel = the independence model
// To get a calculated model for a model IVI:AB:BC:
//   call with projectTo = relevantVars(that model); fitModel = that model
// To get an independence model for a model IVI:AB:BC:
//   call with projectTo = relevantVars(that model); fitModel = the independence model

Table* ManagerBase::projectedFit(Relation* projectTo, Model* fitModel) {

    // save the work tables; also zero out the fitTable1.
    Table* oldFitTable = fitTable1;
    Table* oldData = inputData;
    fitTable1 = nullptr;

//    printf("<br>");
//    printf("OLD FIT TABLE:");
//    oldFitTable->dump(true);

//    printf("OLD DATA TABLE:");
//    oldData->dump(true);

    // project inputData into new table based on projectTo
    int keysize = oldData->getKeySize();
    inputData = new Table(keysize, oldData->getTupleCount());
    makeProjection(oldData, inputData, projectTo);

//    printf("PROJECTED DATA TABLE:");
//    inputData->dump(true);

//    printf("FIT MODEL:");
//    fitModel->dump(true);

    makeFitTable(fitModel);

    // get out the result and reset the work tables
    Table* result = fitTable1;
    fitTable1 = oldFitTable;
    inputData = oldData;


    return result;
}


Model* ManagerBase::projectedModel(Relation* projectTo, Model* model) {

    return model;
}


