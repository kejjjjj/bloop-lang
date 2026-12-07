#pragma once

#include "ast/ast.hpp"
#include "utils/fmt.hpp"

#include <list>
#include <iostream>

namespace bloop::ast {
	using Symbol = bloop::resolver::internal::Symbol;

	struct FunctionDeclarationStatement : Statement {
		FunctionDeclarationStatement(const BloopString& name, std::vector<BloopString>&& params,
			std::unique_ptr<BlockStatement>&& body, const bloop::CodePosition& cp, const bloop::CodePosition& end_cp)
			: Statement(cp), m_sName(name), m_oParams(std::forward<decltype(params)>(params)), 
			m_pBody(std::forward<decltype(body)>(body)), m_oEndPosition(end_cp) {
		}
		[[nodiscard]] constexpr bool IsFunction() const noexcept override { return true; }
		[[nodiscard]] FunctionDeclarationStatement* AsFunction() noexcept override { return this; }
		[[nodiscard]] const bloop::BloopString* GetDeclaredName() const noexcept override { return &m_sName; }

		void Resolve(TResolver& resolver) override {


			if (const auto sym = resolver.ResolveSymbol(m_sName)) {
				if(!sym->m_bIsFunction)
					throw bloop::exception::ResolverError(bloop::fmt::format(BLOOPTEXT("identifier \"{}\" already declared"), m_sName), m_oApproximatePosition);
			} else {
				resolver.DeclareSymbol(m_sName, true, true);
			}

			resolver.m_oDeclaredIdentifiers.push_back({});

			m_oIdentifier = resolver.ResolveIdentifier(m_sName);

			if(resolver.m_oAllFunctions.size() >= bloop::INVALID_SLOT)
				throw exception::ResolverError(bloop::fmt::format(BLOOPTEXT("the code has more than {} functions"), bloop::INVALID_SLOT), m_oApproximatePosition);

			m_uFunctionId = static_cast<bloop::BloopIndex>(resolver.m_oAllFunctions.size());
			resolver.m_oAllFunctions.push_back(this);

			if (m_oParams.size() >= bloop::VARIADIC_PARAMETER_COUNT)
				throw exception::ResolverError(bloop::fmt::format(BLOOPTEXT("function has more than {} parameters"), bloop::VARIADIC_PARAMETER_COUNT - 1u), m_oApproximatePosition);

			resolver.m_oFunctions.push_back({0, this });
			resolver.BeginScope();
			m_iScopeDepth = resolver.m_iScopeDepth;

			const auto savedLoopDepth = resolver.m_iLoopDepth;
			resolver.m_iLoopDepth = 0;
			struct LoopDepthGuard {
				decltype(resolver.m_iLoopDepth)& depth;
				decltype(resolver.m_iLoopDepth) saved;
				~LoopDepthGuard() { depth = saved; }
			} loopGuard{ resolver.m_iLoopDepth, savedLoopDepth };

			std::ranges::for_each(m_oParams, [this, &resolver](const bloop::BloopString& param) {
				if (resolver.ResolveSymbol(param))
					throw bloop::exception::ResolverError(bloop::fmt::format(BLOOPTEXT("identifier \"{}\" already declared"), param), m_oApproximatePosition);
				resolver.DeclareSymbol(param);
			});

			m_pBody->ResolveNoScopeManagement(resolver);
			m_uLocalCount = resolver.m_oFunctions.back().m_uNextSlot;
			resolver.EndScope();
			resolver.m_oFunctions.pop_back();
			resolver.m_oDeclaredIdentifiers.pop_back();

			resolver.m_refMetadata.m_oFunctionDebugInfo.emplace_back(bloop::metadata::Metadata::FunctionDebugInfo{
				.m_uId = m_uFunctionId,
				.m_sName = m_sName,
				.m_uStartLine = std::get<1>(m_oApproximatePosition),
				.m_uEndLine = std::get<1>(m_oEndPosition)
			});
		}

		void PrintInstructions(TBCBuilder& parent) {
			std::cout << bloop::fmt::format(BLOOPTEXT("\n{}: (id: {})\n"), m_sName, m_uFunctionId);
			parent.Print();
		}

		using FunctionContext = bloop::resolver::internal::FunctionContext;
		using CaptureT = std::unordered_map<const Symbol*, bloop::BloopIndex>;
		void PropagateCaptureInward(FunctionDeclarationStatement* prevFunc, std::list<FunctionContext>& nextFunctions, const Symbol* symbol) {

			if(!m_uNextUpValues)
				m_uNextUpValues = std::make_unique<CaptureT>();

			const auto AddLocal = [&] {
				if (m_uNextUpValues->size() >= bloop::INVALID_SLOT)
					throw exception::ResolverError(bloop::fmt::format(BLOOPTEXT("function captures more than {} upvalues"), bloop::INVALID_SLOT), m_oApproximatePosition);
				(*m_uNextUpValues)[symbol] = static_cast<bloop::BloopIndex>(m_uNextUpValues->size());
				if (symbol->m_bCapturedByValue)
					m_oCaptures.push_back({ .m_uSlot = symbol->m_uSlot, .m_bIsLocal = false, .m_bIsGlobal = true });
				else
					m_oCaptures.push_back({ .m_uSlot = symbol->m_uSlot, .m_bIsLocal = true });
			};

			const auto AddUpvalue = [&](bloop::BloopIndex slot) {
				if (m_uNextUpValues->size() >= bloop::INVALID_SLOT)
					throw exception::ResolverError(bloop::fmt::format(BLOOPTEXT("function captures more than {} upvalues"), bloop::INVALID_SLOT), m_oApproximatePosition);
				(*m_uNextUpValues)[symbol] = static_cast<bloop::BloopIndex>(m_uNextUpValues->size());
				m_oCaptures.push_back({ .m_uSlot = slot, .m_bIsLocal = false });
			};

			if (prevFunc) {
				const auto& theseVals = prevFunc->m_uNextUpValues;
				if (theseVals->contains(symbol)) {
					if (!m_uNextUpValues->contains(symbol))
						AddUpvalue(theseVals->at(symbol));
				} else {
					AddLocal();
				}
			} else if (!m_uNextUpValues->contains(symbol)) {
				AddLocal();
			}

			nextFunctions.pop_front();
			if(!nextFunctions.empty())
				return nextFunctions.front().m_pCurrentFunction->PropagateCaptureInward(this, nextFunctions, symbol);
		}

		void EmitByteCode(TBCBuilder& parent) override;
		void EmitCaptures(TBCBuilder& parent);
		void EmitStoreIdentifier(TBCBuilder& parent);

		bloop::BloopString m_sName;
		std::vector<BloopString> m_oParams;
		std::unique_ptr<BlockStatement> m_pBody;
		bloop::CodePosition m_oEndPosition; //where the function block ends

		bloop::BloopIndex m_uFunctionId{ 0 };
		bloop::BloopIndex m_uLocalCount{ 0 };
		bloop::BloopInt m_iScopeDepth{ 0 };

		bloop::resolver::internal::ResolvedIdentifier m_oIdentifier{};

		std::vector<bc::Capture> m_oCaptures;
		std::unique_ptr<CaptureT> m_uNextUpValues;

	};

}